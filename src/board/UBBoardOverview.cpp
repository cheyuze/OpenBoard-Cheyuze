// SPDX-License-Identifier: GPL-3.0-or-later
#include "UBBoardOverview.h"

#include "UBBoardController.h"
#include "UBBoardPaletteManager.h"
#include "UBBoardView.h"
#include "core/UBApplication.h"
#include "core/UBSettings.h"
#include "domain/UBGraphicsScene.h"
#include "gui/UBMainWindow.h"
#include "gui/UBUiTheme.h"
#include "podcast/UBPodcastRecordingPalette.h"
#include "podcast/UBCameraPreviewWindow.h"

#include <QAction>
#include <QApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <QToolButton>
#include <algorithm>
#include <limits>

UBBoardOverview::UBBoardOverview(UBBoardController *board, QAction *fitAll)
    : QWidget(board->controlContainer()), mBoard(board),
      mFitAll(new QToolButton(this)), mCollapse(new QToolButton(this))
{
    setObjectName(QStringLiteral("ubBoardOverview"));
    setAccessibleName(QStringLiteral("画布导航"));
    setAccessibleDescription(QStringLiteral("点击跳转，拖动蓝框或用方向键平移。Esc 取消拖动，Home 返回原点。"));
    setToolTip(accessibleDescription());
    setAttribute(Qt::WA_NoMousePropagation);
    setMouseTracking(true);
    hide();

    // The overview, Settings and the zoom menu share a single command.
    mFitAll->setObjectName(QStringLiteral("ubOverviewFitAll"));
    mFitAll->setDefaultAction(fitAll);
    mFitAll->setText(QStringLiteral("查看全部"));
    mFitAll->setAccessibleName(fitAll->text());
    mFitAll->setToolTip(fitAll->text());
    mFitAll->setIconSize(QSize(16,16));
    connect(mFitAll, &QToolButton::clicked, this, [this] {
        if (mBoard) mBoard->controlView()->setFocus();
    });
    mCollapse->setObjectName(QStringLiteral("ubOverviewToggle"));
    const auto headerStyle = QStringLiteral(
        "QToolButton { background: transparent; border: 1px solid transparent; border-radius: 7px; padding: 0; }"
        "QToolButton#ubOverviewFitAll { color: #2559c7; font-size: 12px; }"
        "QToolButton:hover { background: #eaf1ff; }"
        "QToolButton:pressed { background: #dce8ff; }"
        "QToolButton:focus { border-color: #2563eb; }");
    for (auto *button : {mFitAll, mCollapse}) {
        button->setFocusPolicy(Qt::StrongFocus);
        button->setCursor(Qt::PointingHandCursor);
        button->setStyleSheet(headerStyle);
    }
    connect(mCollapse, &QToolButton::clicked, this, [this] {
        setCollapsed(!mCollapsed);
        UBSettings::settings()->setValue(QStringLiteral("Board/OverviewCollapsed"), mCollapsed);
    });

    mRefresh.setSingleShot(true);
    connect(&mRefresh, &QTimer::timeout, this, &UBBoardOverview::refreshThumbnail);
    connect(board, &UBBoardController::activeSceneChanged, this, &UBBoardOverview::bindScene);
    connect(board, &UBBoardController::controlViewportChanged, this, qOverload<>(&QWidget::update));
    connect(board, &UBBoardController::zoomChanged, this, qOverload<>(&QWidget::update));
    auto *view = board->controlView();
    for (auto *bar : {view->verticalScrollBar(), view->horizontalScrollBar()})
        connect(bar, &QScrollBar::valueChanged, this, qOverload<>(&QWidget::update));
    view->viewport()->installEventFilter(this);
    if (auto *dock = board->paletteManager()->rightPalette())
        dock->installEventFilter(this);
    connect(UBApplication::mainWindow->actionPodcast, &QAction::toggled, this, &UBBoardOverview::scheduleLayout);
    setCollapsed(UBSettings::settings()->value(QStringLiteral("Board/OverviewCollapsed"), false).toBool());
    bindScene();
}

void UBBoardOverview::bindScene()
{
    disconnect(mChanges);
    if (mScene)
        mScene->removeEventFilter(this);
    mScene = mBoard->activeScene().get();
    mThumbnail = {};
    mContent = {};
    endDrag();
    mRefresh.stop();
    if (mScene) {
        mScene->installEventFilter(this);
        mChanges = connect(mScene, &QGraphicsScene::changed, this, &UBBoardOverview::scheduleThumbnail);
    }
    refreshVisibility();
}

void UBBoardOverview::refreshVisibility()
{
    const bool enabled = mScene && mScene->property("borderlessPage").toBool();
    setVisible(enabled);
    if (enabled) {
        arrange();
        raise();
        mRefresh.start(0);
    }
}

void UBBoardOverview::setCollapsed(bool collapsed)
{
    endDrag();
    mCollapsed = collapsed;
    mFitAll->setVisible(!collapsed);
    mCollapse->setIcon(UBUiTheme::icon(collapsed ? QStringLiteral("overview") : QStringLiteral("minus")));
    mCollapse->setIconSize(collapsed ? QSize(21, 21) : QSize(17, 17));
    mCollapse->setToolTip(collapsed ? QStringLiteral("展开画布导航") : QStringLiteral("收起画布导航"));
    mCollapse->setAccessibleName(mCollapse->toolTip());
    setFocusPolicy(collapsed ? Qt::NoFocus : Qt::StrongFocus);
    arrange();
    if (collapsed)
        mRefresh.stop();
    else
        mRefresh.start(0);
    update();
}

bool UBBoardOverview::eventFilter(QObject *object, QEvent *event)
{
    if (object == mScene) {
        if (event->type() == QEvent::DynamicPropertyChange
                && static_cast<QDynamicPropertyChangeEvent*>(event)->propertyName() == "borderlessPage")
            refreshVisibility();
    } else if (event->type() == QEvent::Resize || event->type() == QEvent::Move
            || event->type() == QEvent::Show || event->type() == QEvent::Hide) {
        scheduleLayout();
    }
    return false;
}

void UBBoardOverview::scheduleLayout()
{
    if (mPendingLayout) return;
    mPendingLayout = true;
    QTimer::singleShot(0, this, [this] {
        mPendingLayout = false;
        if (isVisible()) arrange();
    });
}

void UBBoardOverview::arrange()
{
    if (!mBoard) return;
    auto *port = mBoard->controlView()->viewport();
    const QRect board(port->mapTo(parentWidget(), QPoint()), port->size());
    int right = board.right() - 16;
    if (auto *dock = mBoard->paletteManager()->rightPalette(); dock && dock->isVisible()) {
        const int left = dock->mapToGlobal(QPoint()).x() - parentWidget()->mapToGlobal(QPoint()).x();
        if (left > board.center().x()) right = qMin(right, left - 12);
    }
    const bool compact = board.width() < 850 || board.height() < 500;
    const auto size = mCollapsed ? QSize(38,38) : compact ? QSize(150,110) : QSize(192,138);
    QRect box(QPoint(), size);
    // Leave an unobstructed approach to the corner zoom control: starting
    // a stroke just above its hot area must still reach the whiteboard.
    box.moveBottomRight(QPoint(right, board.bottom() - 112));

    // Both recorder and camera are independent top-level windows. Watch
    // their geometry, never their video frames, and keep navigation reachable.
    if ((!mStrip || !mCamera) && UBApplication::mainWindow->actionPodcast->isChecked()) {
        for (auto *window : QApplication::topLevelWidgets()) {
            if (!mStrip) {
                if (auto *strip = qobject_cast<UBPodcastRecordingPalette*>(window)) {
                    mStrip = strip;
                    strip->installEventFilter(this);
                    connect(strip, &UBPodcastRecordingPalette::cameraToggled,
                            this, &UBBoardOverview::scheduleLayout);
                }
            }
            if (!mCamera && qobject_cast<UBCameraPreviewWindow*>(window)) {
                mCamera = window;
                window->installEventFilter(this);
            }
        }
    }
    auto *pages = parentWidget()->findChild<QWidget*>("ubBoardPageNavigationControl");
    QList<QRect> occupied;
    for (auto *widget : {pages, mStrip.data(), mCamera.data()}) {
        if (widget && widget->isVisible()) {
            const QRect bounds(parentWidget()->mapFromGlobal(widget->mapToGlobal(QPoint())), widget->size());
            occupied << bounds.adjusted(-8,-8,8,8);
        }
    }
    // Prefer the lower-right slot. Try upward and leftward alternatives
    // against *all* obstacles so dodging one cannot cover another.
    const QRect preferred = box;
    QList<int> xs{box.right()}, ys{box.bottom()};
    for (const auto &bounds : occupied) {
        xs << bounds.left()-2;
        ys << bounds.top()-2;
    }
    int distance = std::numeric_limits<int>::max();
    for (int x : xs) {
        for (int y : ys) {
            QRect candidate = preferred;
            candidate.moveBottomRight({x,y});
            const int shift = (candidate.topLeft() - preferred.topLeft()).manhattanLength();
            if (shift >= distance || !board.adjusted(6,6,-6,-6).contains(candidate)) continue;
            if (std::any_of(occupied.cbegin(), occupied.cend(),
                            [&candidate](const QRect &r){ return candidate.intersects(r); })) continue;
            distance = shift;
            box = candidate;
        }
    }
    if (box.top() < board.top() + 6) box.moveTop(board.top() + 6);
    if (box.left() < board.left() + 6) box.moveLeft(board.left() + 6);
    setGeometry(box);
    mCollapse->setGeometry(mCollapsed ? rect().adjusted(2,2,-2,-2) : QRect(width()-33, 2, 30, 29));
    if (!mCollapsed) {
        const int buttonWidth = compact ? 32 : 84;
        mFitAll->setToolButtonStyle(compact ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextBesideIcon);
        mFitAll->setGeometry(mCollapse->x()-buttonWidth-2, 2, buttonWidth, 29);
    }
}

void UBBoardOverview::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    scheduleLayout();
    if (!mCollapsed) mRefresh.start(0);
}

void UBBoardOverview::hideEvent(QHideEvent *event)
{
    mRefresh.stop();
    endDrag();
    QWidget::hideEvent(event);
}

void UBBoardOverview::scheduleThumbnail()
{
    // Batch edits. Panning only moves the viewport rectangle over cached ink.
    if (isVisible() && !mCollapsed && !mRefresh.isActive())
        mRefresh.start(180);
}

void UBBoardOverview::refreshThumbnail()
{
    if (!mScene || !mBoard || !isVisible() || mCollapsed) return;
    // Drawing the complete scene on the GUI thread competes with pen input.
    // Keep the live viewport box, but coalesce strokes until the pen is up.
    if (mPressed || mBoard->controlView()->hasActiveStroke()
            || mScene->renderingContext() != UBGraphicsScene::Screen) {
        scheduleThumbnail();
        return;
    }
    mContent = mScene->annotationsBoundingRect();
    mThumbnail = {};
    if (!mContent.isEmpty()) {
        // Fixed pixel budget even if two notes are kilometres apart. Render
        // only the content extent; empty space and the view box are live.
        const QSize budget = QSize(384,208) * devicePixelRatioF();
        const auto size = mContent.size().scaled(budget, Qt::KeepAspectRatio)
                .toSize().expandedTo(QSize(2,2));
        mThumbnail = QImage(size, QImage::Format_ARGB32_Premultiplied);
        mThumbnail.fill(Qt::transparent);
        QPainter painter(&mThumbnail);
        painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        mScene->setRenderingContext(UBGraphicsScene::Overview);
        mScene->render(&painter, mThumbnail.rect(), mContent, Qt::IgnoreAspectRatio);
        mScene->setRenderingContext(UBGraphicsScene::Screen);
    }
    update();
}

QRectF UBBoardOverview::mapArea() const
{
    return QRectF(rect()).adjusted(8, 33, -8, -8);
}

QRectF UBBoardOverview::visibleScene() const
{
    auto *view = mBoard->controlView();
    return view->viewportTransform().inverted().mapRect(QRectF(view->viewport()->rect()));
}

QTransform UBBoardOverview::sceneToMap() const
{
    if (mPressed) return mDragMapping;
    if (!mScene || !mBoard) return {};
    const auto area = mapArea().adjusted(5, 5, -5, -5);
    // An infinite scene has no meaningful sceneRect(). Keep the original
    // page as a landmark, including when panned onto completely empty space.
    QRectF origin(QPointF(), mScene->nominalSize());
    origin.moveCenter(QPointF());
    const auto world = origin.united(mContent).united(visibleScene());
    if (world.isEmpty() || area.isEmpty()) return {};
    const qreal s = qMin(area.width()/world.width(), area.height()/world.height());
    QTransform tx;
    tx.translate(area.center().x(), area.center().y());
    tx.scale(s,s);
    tx.translate(-world.center().x(), -world.center().y());
    return tx;
}

QRectF UBBoardOverview::viewportBox() const
{
    if (!mScene || !mBoard || mCollapsed) return {};
    return sceneToMap().mapRect(visibleScene());
}

void UBBoardOverview::paintEvent(QPaintEvent *)
{
    if (!mScene || !mBoard) return;
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    p.setPen(QPen(hasFocus() ? UBUiTheme::blue() : QColor("#cbd6e5"), hasFocus() ? 2 : 1));
    p.setBrush(Qt::white);
    p.drawRoundedRect(QRectF(rect()).adjusted(1,1,-1,-1), 12,12);
    if (mCollapsed) return;
    QFont font = p.font();
    font.setPixelSize(12);
    font.setWeight(QFont::DemiBold);
    p.setFont(font);
    p.setPen(UBUiTheme::muted());
    p.drawText(QRect(12, 1, mFitAll->x()-14, 31), Qt::AlignVCenter | Qt::AlignLeft, accessibleName());
    const auto area = mapArea();
    p.setBrush(mScene->isDarkBackground() ? Qt::black : QColor("#f7f9fc"));
    p.setPen(UBUiTheme::border());
    p.drawRoundedRect(area, 5, 5);
    p.setClipRect(area);
    const auto tx = sceneToMap();
    if (!mThumbnail.isNull())
        p.drawImage(tx.mapRect(mContent), mThumbnail);
    const auto origin = tx.map(QPointF());
    p.setPen(QPen(QColor("#8193ab"), 1.2));
    p.drawLine(origin-QPointF(3,0), origin+QPointF(3,0));
    p.drawLine(origin-QPointF(0,3), origin+QPointF(0,3));
    auto box = viewportBox();
    const auto center = box.center();
    box.setSize(box.size().expandedTo(QSizeF(5,5)));
    box.moveCenter(center);
    QColor tint = UBUiTheme::blue();
    tint.setAlpha(mDragging ? 50 : 23);
    p.setBrush(tint);
    p.setPen(QPen(UBUiTheme::blue(), 1.8));
    p.drawRoundedRect(box, 2, 2);
}

void UBBoardOverview::endDrag()
{
    if (!mPressed) return;
    mPressed = mDragging = mGrabbedViewport = false;
    unsetCursor();
    update();
}

bool UBBoardOverview::event(QEvent *event)
{
    if (mPressed && (event->type() == QEvent::WindowDeactivate || event->type() == QEvent::UngrabMouse))
        endDrag();
    if (mPressed && event->type() == QEvent::ShortcutOverride
            && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape) {
        event->accept();
        return true;
    }
    return QWidget::event(event);
}

void UBBoardOverview::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton || !mBoard || !mScene || mCollapsed
            || !mapArea().contains(event->position())) {
        event->ignore();
        return;
    }
    mDragMapping = sceneToMap();
    mStartCenter = visibleScene().center();
    mPress = event->position();
    mGrabbedViewport = viewportBox().adjusted(-7,-7,7,7).contains(mPress);
    mDragging = false;
    mPressed = true;
    setCursor(Qt::ClosedHandCursor);
    event->accept();
}

void UBBoardOverview::mouseMoveEvent(QMouseEvent *event)
{
    if (mCollapsed || !mScene || !mBoard) return;
    const auto pos = event->position();
    if (mPressed && !event->buttons().testFlag(Qt::LeftButton))
        endDrag();
    if (!mPressed) {
        if (!mapArea().contains(pos)) unsetCursor();
        else setCursor(viewportBox().adjusted(-7,-7,7,7).contains(pos)
                       ? Qt::OpenHandCursor : Qt::PointingHandCursor);
        return;
    }
    // A few pixels on the map may span an entire page of notes.
    if ((pos - mPress).manhattanLength() >= 3)
        mDragging = true;
    if (mDragging)
        navigate(pos);
    event->accept();
}

void UBBoardOverview::navigate(const QPointF &point)
{
    const auto area = mapArea().adjusted(4,4,-4,-4);
    const QPointF bounded(qBound(area.left(), point.x(), area.right()),
                          qBound(area.top(), point.y(), area.bottom()));
    const auto inverse = mDragMapping.inverted();
    emit centerRequested(mDragging && mGrabbedViewport ? mStartCenter + inverse.map(bounded) - inverse.map(mPress)
                                 : inverse.map(bounded));
    update();
}

void UBBoardOverview::mouseReleaseEvent(QMouseEvent *event)
{
    if (!mPressed || event->button() != Qt::LeftButton) return;
    mDragging |= (event->position() - mPress).manhattanLength() >= 3;
    if (mBoard && mScene && (mDragging || mapArea().contains(event->position())))
        navigate(event->position());
    endDrag();
    if (mBoard) mBoard->controlView()->setFocus();
    event->accept();
}

void UBBoardOverview::keyPressEvent(QKeyEvent *event)
{
    if (!mBoard || !mScene || mCollapsed)
        return QWidget::keyPressEvent(event);
    const auto visible = visibleScene();
    QPointF delta;
    switch (event->key()) {
    case Qt::Key_Left: delta.setX(-visible.width() / 4); break;
    case Qt::Key_Right: delta.setX(visible.width() / 4); break;
    case Qt::Key_Up: delta.setY(-visible.height() / 4); break;
    case Qt::Key_Down: delta.setY(visible.height() / 4); break;
    case Qt::Key_Home: emit centerRequested(QPointF()); return;
    case Qt::Key_Escape:
        if (mPressed) {
            endDrag();
            emit centerRequested(mStartCenter);
        }
        mBoard->controlView()->setFocus();
        return;
    default: return QWidget::keyPressEvent(event);
    }
    emit centerRequested(visible.center() + delta);
}
