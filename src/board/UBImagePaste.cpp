// SPDX-License-Identifier: GPL-3.0-or-later
#include "UBImagePaste.h"

#include "UBBoardController.h"
#include "UBBoardPaletteManager.h"
#include "UBBoardView.h"
#include "UBDrawingController.h"
#include "core/UBApplication.h"
#include "core/UBMimeData.h"
#include "core/UBPersistenceManager.h"
#include "core/UBSettings.h"
#include "document/UBDocumentProxy.h"
#include "domain/UBGraphicsItemUndoCommand.h"
#include "domain/UBGraphicsPixmapItem.h"
#include "domain/UBGraphicsScene.h"
#include "domain/UBGraphicsSvgItem.h"
#include "domain/UBImageTransform.h"
#include "frameworks/UBFileSystemUtils.h"
#include "podcast/UBCameraPreviewWindow.h"
#include "podcast/UBPodcastRecordingPalette.h"

#include <QImageReader>
#include <QSaveFile>
#include <QScrollBar>
#include <QSvgRenderer>
#include <QTimer>
#include <algorithm>
#include <memory>
#include <tuple>

// Work in logical viewport pixels. The board can be far away from the paper
// origin, and a palette can cover a part of the viewport without resizing it.
QRectF UBImagePaste::visibleBoard(UBBoardController* board)
{
    QWidget* port = board->controlView()->viewport();
    QRectF area(port->rect());
    auto* palettes = board->paletteManager();
    auto reserveDock = [&](UBDockPalette* dock, bool left) {
        if (!dock || !dock->isVisible()) return;
        QRect occupied = dock->geometry().united(dock->getTabPaletteRect());
        occupied.moveTopLeft(port->mapFromGlobal(dock->parentWidget()->mapToGlobal(occupied.topLeft())));
        if (!occupied.intersects(port->rect())) return;
        if (left) area.setLeft(qMax(area.left(), qreal(occupied.right()+1)));
        else area.setRight(qMin(area.right(), qreal(occupied.left())));
    };
    reserveDock(palettes->leftPalette(), true);
    reserveDock(palettes->rightPalette(), false);
    auto reserveBottom = [&](QWidget* widget) {
        if (!widget || !widget->isVisible()) return;
        const QRectF frame(port->mapFromGlobal(widget->mapToGlobal(QPoint())), widget->size());
        if (frame.intersects(area) && frame.top() > area.height() / 2)
            area.setBottom(qMin(area.bottom(), frame.top()));
    };
    for (const auto& name : {"ubBoardZoomControl", "ubBoardUndoRedoControl", "ubBoardPageNavigationControl"})
        reserveBottom(port->window()->findChild<QWidget*>(QLatin1String(name)));
    for (auto* widget : QApplication::topLevelWidgets())
        if (qobject_cast<UBPodcastRecordingPalette*>(widget)) reserveBottom(widget);
    if (area.width() < 80 || area.height() < 80) area = port->rect();
    return area;
}

namespace {
using namespace UBImageTransform;

QRectF fitInside(QRectF rect, const QRectF& area)
{
    rect.moveLeft(qBound(area.left(), rect.left(), qMax(area.left(), area.right()-rect.width())));
    rect.moveTop(qBound(area.top(), rect.top(), qMax(area.top(), area.bottom()-rect.height())));
    return rect;
}

// Floaters only consume their own rectangle, not the whole right or bottom
// edge. Keep the pointer anchor whenever possible and never rescale an image
// just to avoid a floating control. Subsequent manual drags remain unrestricted.
QRectF initialPlacement(QWidget *port, const QRectF &target, const QRectF &safe)
{
    QList<QRectF> obstacles;
    auto reserve = [&](QWidget *widget) {
        if (!widget || !widget->isVisible() || widget->isMinimized()) return;
        const QRectF box(port->mapFromGlobal(widget->mapToGlobal(QPoint())), widget->size());
        if (box.intersects(QRectF(port->rect())))
            obstacles.append(box.adjusted(-14, -14, 14, 36)); // corner targets and top grip
    };
    reserve(port->window()->findChild<QWidget*>("ubBoardOverview"));
    for (auto *window : QApplication::topLevelWidgets())
        if (qobject_cast<UBCameraPreviewWindow*>(window) || qobject_cast<UBPodcastRecordingPalette*>(window))
            reserve(window);

    QRectF best = fitInside(target, safe);
    if (std::none_of(obstacles.cbegin(), obstacles.cend(),
                     [&](const QRectF &r){ return r.intersects(best); }))
        return best;

    QList<qreal> xs{best.left(), safe.left(), safe.right() - best.width()};
    QList<qreal> ys{best.top(), safe.top(), safe.bottom() - best.height()};
    for (const auto &r : obstacles) {
        xs << r.left() - best.width() << r.right();
        ys << r.top() - best.height() << r.bottom();
    }
    // With a large camera on a small screen there may be no fully clear
    // rectangle. Prioritise the controls, then visible area, then distance.
    auto score = [&](const QRectF &box) {
        int blocked = 0;
        qreal covered = 0;
        for (const auto &r : obstacles) {
            const auto overlap = r.intersected(box);
            covered += overlap.width() * overlap.height();
            for (auto p : {box.topLeft(), box.topRight(), box.bottomLeft(), box.bottomRight(),
                           QPointF(box.center().x(), box.top())})
                blocked += r.contains(p) && r.intersects(box);
        }
        return std::make_tuple(blocked, covered, QLineF(box.center(),target.center()).length());
    };
    auto bestScore = score(best);
    for (auto x : xs) for (auto y : ys) {
        const QRectF candidate = fitInside(QRectF(QPointF(x,y),target.size()),safe);
        const auto value = score(candidate);
        if (value < bestScore) {
            best = candidate;
            bestScore = value;
        }
    }
    return best;
}

struct Picture {
    QPointer<QObject> owner;
    QGraphicsItem* item;
    QTransform original;
    QPointF center;
};

QRectF boundsOf(const QList<Picture>& pictures)
{
    QRectF r;
    for (const auto& picture : pictures)
        r |= picture.item->sceneBoundingRect();
    return r;
}

// Transform the original objects, never resample the source. Scaling in
// scene coordinates also preserves rotations, flips and multi-image spacing.
void place(const QList<Picture>& pictures, const QPointF& oldCenter, const QPointF& center, qreal scale)
{
    for (const auto& p : pictures) {
        p.item->setTransform(p.original * QTransform::fromScale(scale,scale));
        const auto delta = center + (p.center-oldCenter)*scale - p.item->sceneBoundingRect().center();
        p.item->moveBy(delta.x(), delta.y());
    }
}

constexpr int Move = 8, None = -1;
constexpr int corners[] = {TopLeft, TopRight, BottomRight, BottomLeft};
constexpr auto previewName = "ubImagePastePreview";

// This widget belongs to the teacher's viewport, never the scene. Only the
// grip and four handles intercept events; pressing on a picture goes through
// to the normal tool, including the very first pressure-sensitive pen sample.
class Placement final : public QWidget {
public:
    Placement(UBBoardController* board, const QList<Picture>& items, const QRectF& area,
              const QUndoCommand* paste)
        : QWidget(board->controlView()->viewport()), mBoard(board), mView(board->controlView()),
          mItems(items), mArea(area), mPaste(paste), mStack(UBApplication::undoStack)
    {
        setObjectName(QLatin1String(previewName));
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setFocusPolicy(Qt::NoFocus);
        setAccessibleName(QStringLiteral("调整粘贴图片"));
        setAccessibleDescription(QStringLiteral("拖动顶端移动，方向键微调，四角缩放，落笔完成，Esc 取消粘贴"));
        setGeometry(parentWidget()->rect());
        mRect = screenBounds();
        for (const auto& p : mItems)
            connect(p.owner, &QObject::destroyed, this, &Placement::finish);
        connect(board, &UBBoardController::activeSceneChanged, this, &Placement::finish);
        connect(board, &UBBoardController::zoomChanged, this, &Placement::finish);
        connect(UBDrawingController::drawingController(), &UBDrawingController::stylusToolChanged,
                this, &Placement::finish);
        connect(mView->horizontalScrollBar(), &QScrollBar::valueChanged, this, &Placement::finish);
        connect(mView->verticalScrollBar(), &QScrollBar::valueChanged, this, &Placement::finish);
        if (mStack) connect(mStack, &QUndoStack::indexChanged, this, &Placement::finish);
        qApp->installEventFilter(this);
        show();
        const auto key = QStringLiteral("Board/SeenPictureGripHint");
        if (!UBSettings::settings()->value(key).toBool()) {
            mIntroduce = true;
            UBSettings::settings()->setValue(key, true);
            QTimer::singleShot(3500, this, [this] { mIntroduce = false; update(); });
        }
    }

    void finish()
    {
        if (!mActive) return;
        mActive = false;
        qApp->removeEventFilter(this);
        setObjectName(QString());
        clearCursor();
        hide();
        deleteLater();
    }

private:
    QRectF screenBounds() const
    {
        return mView->viewportTransform().mapRect(boundsOf(mItems));
    }

    QRectF grip() const { return {mRect.center().x()-24, mRect.top()-31, 48, 24}; }

    int hit(QPointF pos) const
    {
        if (grip().adjusted(-3,-3,3,3).contains(pos)) return Move;
        int best = None;
        qreal distance = 12;
        for (int handle : corners) {
            const qreal d = QLineF(pos, point(mRect,handle)).length();
            if (d < distance) { distance = d; best = handle; }
        }
        return best;
    }

    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QColor blue("#2563eb");
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(Qt::white, 3));
        painter.drawRect(mRect);
        painter.setPen(QPen(blue, 1.5));
        painter.drawRect(mRect);
        for (int handle : corners) {
            const auto pos = point(mRect,handle);
            painter.setBrush(mHover == handle ? blue : QColor(Qt::white));
            painter.drawRoundedRect(QRectF(pos.x()-5, pos.y()-5, 10, 10), 2, 2);
        }
        const bool active = mHover == Move;
        painter.setBrush(active ? blue : QColor(Qt::white));
        painter.drawRoundedRect(grip(), 7, 7);
        painter.setPen(Qt::NoPen);
        painter.setBrush(active ? QColor(Qt::white) : blue);
        for (int x : {-9,-3,3,9})
            for (int y : {-3,3})
                painter.drawEllipse(grip().center()+QPointF(x,y), 1.5, 1.5);
        if (mDrag == None && (active || mIntroduce)) {
            const auto message = QStringLiteral("拖动移动 · 方向键微调 · 四角缩放 · Esc 取消");
            auto font = painter.font();
            font.setPixelSize(12);
            painter.setFont(font);
            const int w = painter.fontMetrics().horizontalAdvance(message) + 22;
            const qreal y = grip().top() >= 38 ? grip().top() - 35 : grip().bottom() + 5;
            auto hint = fitInside(QRectF(grip().center().x() - w/2., y, w, 29), rect());
            painter.setBrush(QColor("#233951"));
            painter.drawRoundedRect(hint, 7, 7);
            painter.setPen(Qt::white);
            painter.drawText(hint, Qt::AlignCenter, message);
        }
    }

    void clearCursor()
    {
        if (mHover == None) return;
        mHover = None;
        mView->setToolCursor(UBDrawingController::drawingController()->stylusTool());
        update();
    }

    void hover(int handle)
    {
        if (handle == None) { clearCursor(); return; }
        if (handle != mHover) { mHover = handle; update(); }
        mView->viewport()->setCursor(handle == Move ?
            (mDrag == Move ? Qt::ClosedHandCursor : Qt::OpenHandCursor) :
            (handle == TopLeft || handle == BottomRight ? Qt::SizeFDiagCursor : Qt::SizeBDiagCursor));
    }

    bool current() const
    {
        for (const auto& p : mItems)
            if (!p.owner || p.item->scene() != mBoard->activeScene().get() || p.item->isSelected()
                    || p.item->parentItem() || p.item->data(UBGraphicsItemData::ItemLocked).toBool())
                return false;
        return true;
    }

    void begin(int handle, QPointF pos)
    {
        mIntroduce = false;
        mDrag = handle;
        mStart = pos;
        mInitial = mRect;
        for (auto& p : mItems) {
            p.original = p.item->transform();
            p.center = p.item->sceneBoundingRect().center();
        }
        hover(handle);
    }

    void adjust(QPointF pos)
    {
        const auto delta = pos-mStart;
        bool invertible;
        auto inverse = mView->viewportTransform().inverted(&invertible);
        if (!invertible) return;
        QRectF target = mInitial;
        qreal scale = 1;
        if (mDrag == Move) {
            target = fitInside(mInitial.translated(delta),mArea);
        } else {
            const auto anchor = point(mInitial,(mDrag+4)%8);
            const auto vector = point(mInitial,mDrag)-anchor;
            const auto widthLimit = vector.x() < 0 ? anchor.x()-mArea.left() : mArea.right()-anchor.x();
            const auto heightLimit = vector.y() < 0 ? anchor.y()-mArea.top() : mArea.bottom()-anchor.y();
            const auto limit = qMin(widthLimit/mInitial.width(),heightLimit/mInitial.height());
            const qreal minimum = qMin(1., 36./qMax(mInitial.width(),mInitial.height()));
            scale = qBound(minimum, 1.+QPointF::dotProduct(delta,vector) /
                           QPointF::dotProduct(vector,vector), qMax(1.,limit));
            target = QRectF(anchor, anchor+vector*scale).normalized();
        }
        place(mItems, inverse.map(mInitial.center()), inverse.map(target.center()), scale);
        mRect = screenBounds();
        mBoard->activeScene()->setModified(true);
        update();
    }

    bool eventFilter(QObject* receiver, QEvent* event) override
    {
        if (!mActive) return false;
        const auto type = event->type();
        const bool canvas = receiver == parentWidget() || receiver == mView;
        if ((canvas && (type == QEvent::Hide || type == QEvent::Resize || type == QEvent::Wheel))
                || type == QEvent::ApplicationDeactivate) {
            finish();
            return false;
        }
        if ((type == QEvent::KeyPress || type == QEvent::ShortcutOverride || type == QEvent::KeyRelease)
                && (canvas || receiver == mView->window())
                && !QApplication::activePopupWidget() && !QApplication::activeModalWidget()) {
            auto* key = static_cast<QKeyEvent*>(event);
            const int k = key->key();
            if (k >= Qt::Key_Left && k <= Qt::Key_Down &&
                    (key->modifiers() == Qt::NoModifier || key->modifiers() == Qt::ShiftModifier)) {
                if (!current()) { finish(); return false; }
                key->accept();
                if (type == QEvent::KeyPress && mDrag == None) {
                    const int step = key->modifiers() == Qt::ShiftModifier ? 10 : 1;
                    const QPointF delta(k == Qt::Key_Left ? -step : k == Qt::Key_Right ? step : 0,
                                        k == Qt::Key_Up ? -step : k == Qt::Key_Down ? step : 0);
                    begin(Move, {});
                    adjust(delta);
                    mDrag = None;
                    clearCursor();
                    mBoard->activeScene()->refreshContentViews();
                }
                return true;
            }
            if (type == QEvent::KeyRelease) return false;
            if (key->modifiers() != Qt::NoModifier) return false;
            if (k != Qt::Key_Escape && k != Qt::Key_Return && k != Qt::Key_Enter)
                return false;
            key->accept();
            if (type == QEvent::ShortcutOverride) return true;
            const bool cancel = k == Qt::Key_Escape && current() && mPaste && mStack
                    && mStack == UBApplication::undoStack && mStack->index() > 0
                    && mStack->command(mStack->index()-1) == mPaste;
            finish();
            if (cancel) mBoard->undo();
            return true;
        }
        if (!canvas) return false;
        if (type == QEvent::Leave && mDrag == None) clearCursor();
        const bool down = type == QEvent::MouseButtonPress || type == QEvent::MouseButtonDblClick
                || type == QEvent::TabletPress;
        const bool up = type == QEvent::MouseButtonRelease || type == QEvent::TabletRelease;
        const bool move = type == QEvent::MouseMove || type == QEvent::TabletMove;
        if (!down && !up && !move) return false;
        if (!current()) { finish(); return false; }
        auto* pointer = static_cast<QSinglePointEvent*>(event);
        const auto pos = receiver == mView ? mView->viewport()->mapFromGlobal(pointer->globalPosition())
                                           : pointer->position();
        const int handle = hit(pos);
        if (down) {
            if (handle == None || pointer->button() != Qt::LeftButton) {
                finish();
                return false;
            }
            begin(handle,pos);
        } else if (mDrag != None) {
            if (up && pointer->button() != Qt::LeftButton) return false;
            adjust(pos);
            if (up) {
                mDrag = None;
                hover(hit(pos));
                mBoard->activeScene()->refreshContentViews();
            }
        } else if (move && !pointer->buttons()) {
            hover(handle);
            if (handle == None) return false;
        } else return false;
        event->accept();
        return true;
    }

    UBBoardController* mBoard;
    UBBoardView* mView;
    QList<Picture> mItems;
    QRectF mArea, mRect, mInitial;
    const QUndoCommand* mPaste;
    QPointer<QUndoStack> mStack;
    bool mIntroduce = false;
    bool mActive = true;
    QPointF mStart;
    int mHover = None, mDrag = None;
};

// Decode and save under a new image id before touching the history. This
// prevents broken clipboard formats or a failed disk write creating a blank
// undo step. Reuse the board's native PNG / png.<format> / SVG asset layout.
struct Source {
    QByteArray bytes;
    QUrl url;
    UBItem* copy = nullptr;
    QImage pixels;
    bool svg = false;
};

std::unique_ptr<QGraphicsItem> prepare(Source& src, const QString& directory, bool& writeFailed)
{
    std::unique_ptr<QGraphicsItem> item;
    QString suffix;
    if (src.svg) {
        auto svg = std::make_unique<UBGraphicsSvgItem>(src.bytes);
        if (!svg->renderer() || !svg->renderer()->isValid() || svg->boundingRect().isEmpty()) return {};
        if (!src.copy) {
            const auto s = 1./UBApplication::boardController->systemScaleFactor();
            svg->setTransform(QTransform::fromScale(s,s));
        }
        suffix = QStringLiteral("svg");
        item = std::move(svg);
    } else {
        auto raster = std::make_unique<UBGraphicsPixmapItem>();
        suffix = QStringLiteral("png");
        if (!src.bytes.isEmpty()) {
            QBuffer buffer(&src.bytes);
            QImageReader reader(&buffer);
            reader.setAutoTransform(true);
            const auto format = reader.format();
            const auto image = reader.read();
            if (image.isNull()) return {};
            raster->setPixmap(QPixmap::fromImage(image));
            if (format != "png") suffix += "." + QString::fromLatin1(format);
        } else if (!src.copy) {
            if (src.pixels.isNull()) return {};
            raster->setPixmap(QPixmap::fromImage(src.pixels));
        }
        item = std::move(raster);
    }
    auto* stored = dynamic_cast<UBItem*>(item.get());
    if (src.copy) src.copy->copyItemParameters(stored);
    else stored->setSourceUrl(src.url);
    if (item->boundingRect().isEmpty()) return {};
    item->setFlag(QGraphicsItem::ItemIsMovable);
    item->setFlag(QGraphicsItem::ItemIsSelectable);

    const auto path = directory + "/" + stored->uuid().toString() + "." + suffix;
    QSaveFile file(path);
    const bool ok = QDir().mkpath(directory) && file.open(QIODevice::WriteOnly)
        && (!src.bytes.isEmpty() ? file.write(src.bytes)==src.bytes.size()
                                : static_cast<UBGraphicsPixmapItem*>(item.get())->pixmap().save(&file,"png"))
        && file.commit();
    if (!ok) { writeFailed = true; return {}; }
    return item;
}

bool collect(const QMimeData* mime, QList<Source>& sources)
{
    if (const auto* internal = qobject_cast<const UBMimeDataGraphicsItem*>(mime)) {
        auto items = internal->items();
        for (auto* item : items)
            if (!dynamic_cast<UBGraphicsPixmapItem*>(item) && !dynamic_cast<UBGraphicsSvgItem*>(item))
                return false; // mixed content follows the normal OpenBoard clipboard path
        std::stable_sort(items.begin(),items.end(),[](UBItem* a, UBItem* b) {
            return dynamic_cast<QGraphicsItem*>(a)->data(UBGraphicsItemData::ItemOwnZValue).toReal()
                 < dynamic_cast<QGraphicsItem*>(b)->data(UBGraphicsItemData::ItemOwnZValue).toReal();
        });
        for (auto* item : items) {
            Source source;
            source.copy = item;
            if (auto* svg = dynamic_cast<UBGraphicsSvgItem*>(item)) {
                source.svg = true;
                source.bytes = svg->fileData();
            }
            sources.append(source);
        }
        return !sources.isEmpty();
    }

    // Prefer in-memory content to URLs advertised by Office and browsers.
    for (const auto& format : mime->formats()) {
        const auto type = UBFileSystemUtils::mimeTypeFromString(format);
        if (type != UBMimeType::VectorImage && type != UBMimeType::RasterImage) continue;
        Source source;
        source.bytes = mime->data(format);
        if (source.bytes.isEmpty()) continue;
        source.svg = type == UBMimeType::VectorImage;
        sources.append(source);
        return true;
    }
    if (mime->hasImage()) {
        Source source;
        source.pixels = qvariant_cast<QImage>(mime->imageData());
        if (!source.pixels.isNull()) { sources.append(source); return true; }
    }
    if (!mime->hasUrls()) return false;
    for (const QUrl& url : mime->urls()) {
        if (!url.isLocalFile()) return false;
        const auto type = UBFileSystemUtils::mimeTypeFromString(
            UBFileSystemUtils::mimeTypeFromFileName(url.toLocalFile()));
        if (type != UBMimeType::RasterImage && type != UBMimeType::VectorImage) return false;
        Source source;
        source.svg = type == UBMimeType::VectorImage;
        source.url = url;
        sources.append(source);
    }
    return !sources.isEmpty();
}
} // namespace

bool UBImagePaste::handle(UBBoardController* board, const QMimeData* mime, const QPointF& anchor)
{
    auto* view = board->controlView();
    auto* port = view->viewport();
    if (auto* old = dynamic_cast<Placement*>(port->findChild<QWidget*>(
            QLatin1String(previewName),Qt::FindDirectChildrenOnly)))
        old->finish();

    QList<Source> sources;
    if (!collect(mime,sources)) return false;
    const auto scene = board->activeScene();
    const auto doc = scene->document();
    if (!doc) return true;
    const QString directory = doc->persistencePath()+"/"+UBPersistenceManager::imageDirectory;
    const auto transform = view->viewportTransform();
    bool valid = false;
    const auto inverse = transform.inverted(&valid);
    if (!valid) return true;

    QList<Picture> pictures;
    QSet<QGraphicsItem*> added;
    bool writeFailed = false;
    bool locked = false;
    for (auto& src : sources) {
        if (src.url.isLocalFile()) {
            QFile file(src.url.toLocalFile());
            if (!file.open(QIODevice::ReadOnly)) continue;
            src.bytes = file.readAll();
        }
        auto item = prepare(src, directory, writeFailed);
        if (!item && !writeFailed && sources.size()==1 && !src.bytes.isEmpty() && mime->hasImage()) {
            // Some applications offer an empty/invalid encoded flavor and
            // a usable native bitmap at the same time.
            src.bytes.clear();
            src.svg = false;
            src.pixels = qvariant_cast<QImage>(mime->imageData());
            item = prepare(src, directory, writeFailed);
        }
        if (!item) continue;
        if (pictures.isEmpty()) scene->deselectAllItems();
        if (!src.copy) {
            const QPointF offset = QPointF(15,15)*pictures.size();
            item->setPos(anchor + offset - item->sceneBoundingRect().center());
        }
        auto* graphic = item.release();
        scene->addItem(graphic);
        scene->arrangeImage(graphic, UBImageLayerPolicy::BelowInk, false);
        added.insert(graphic);
        locked |= graphic->data(UBGraphicsItemData::ItemLocked).toBool();
        pictures.append({dynamic_cast<QObject*>(graphic), graphic, graphic->transform(),
                         graphic->sceneBoundingRect().center()});
    }
    if (pictures.size() != sources.size()) {
        UBApplication::showMessage(writeFailed
            ? QStringLiteral("图片未能写入文档，请检查磁盘空间和写入权限后重试。")
            : QStringLiteral("有图片无法读取，请重新截图或复制原图。"));
    }
    if (pictures.isEmpty()) return true;

    const auto visible = visibleBoard(board);
    const auto safe = visible.adjusted(14, 38, -14, -14);
    const auto bounds = boundsOf(pictures);
    const auto size = transform.mapRect(bounds).size();
    // An internal multi-selection is an existing layout, possibly spanning
    // several screens. Keep its exact spacing instead of shrinking a spread
    // into illegible thumbnails. Its ordinary selection controls stay usable.
    const bool layout = sources.front().copy && pictures.size() > 1;
    const qreal scale = layout ? 1. : std::min({1., visible.width()*.75/size.width(), visible.height()*.55/size.height(),
                                             safe.width()/size.width(), safe.height()/size.height()});
    QRectF target(QPointF(),size*scale);
    target.moveCenter(transform.map(anchor));
    const bool fits = target.width() <= safe.width() && target.height() <= safe.height();
    if (fits) target = initialPlacement(port,target,safe);
    place(pictures, bounds.center(), inverse.map(target.center()), scale);

    UBGraphicsItemUndoCommand* command = nullptr;
    if (scene->isURStackIsEnabled() && UBApplication::undoStack) {
        command = new UBGraphicsItemUndoCommand(scene, QSet<QGraphicsItem*>(), added);
        command->setText(QStringLiteral("粘贴图片"));
        UBApplication::undoStack->push(command);
    }
    doc->setMetaData(UBSettings::documentUpdatedAt, UBStringUtils::toUtcIsoDateTime(QDateTime::currentDateTime()));
    if (command && !locked && fits && port->isVisible()) {
        view->setFocus(Qt::OtherFocusReason);
        new Placement(board, pictures, safe, command);
    }
    scene->refreshContentViews();
    return true;
}
