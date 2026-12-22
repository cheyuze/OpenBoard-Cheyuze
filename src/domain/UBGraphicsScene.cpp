/*
 * Copyright (C) 2015-2022 Département de l'Instruction Publique (DIP-SEM)
 *
 * Copyright (C) 2013 Open Education Foundation
 *
 * Copyright (C) 2010-2013 Groupement d'Intérêt Public pour
 * l'Education Numérique en Afrique (GIP ENA)
 *
 * This file is part of OpenBoard.
 *
 * OpenBoard is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, version 3 of the License,
 * with a specific linking exception for the OpenSSL project's
 * "OpenSSL" library (or with modified versions of it that use the
 * same license as the "OpenSSL" library).
 *
 * OpenBoard is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with OpenBoard. If not, see <http://www.gnu.org/licenses/>.
 */




#include "UBGraphicsScene.h"

#include <QtGui>
#include <QtSvg>
#include <QGraphicsView>
#include <QGraphicsVideoItem>
#include <QGraphicsObject>
#include <QElapsedTimer>
#include <QTimer>
#include <cmath>

#include "frameworks/UBGeometryUtils.h"

#include "core/UBApplication.h"
#include "core/UBSettings.h"
#include "core/UBApplicationController.h"
#include "core/UBPersistenceManager.h"
#include "core/UBTextTools.h"

#include "gui/UBMagnifer.h"
#include "gui/UBMainWindow.h"
#include "gui/UBResources.h"

#include "tools/UBGraphicsRuler.h"
#include "tools/UBGraphicsAxes.h"
#include "tools/UBGraphicsProtractor.h"
#include "tools/UBGraphicsCompass.h"
#include "tools/UBGraphicsTriangle.h"
#include "tools/UBGraphicsCurtainItem.h"
#include "tools/UBGraphicsCache.h"

#include "document/UBDocumentProxy.h"

#include "board/UBBoardController.h"
#include "board/UBDrawingController.h"
#include "board/UBBoardView.h"

#include "UBGraphicsItemUndoCommand.h"
#include "UBGraphicsItemGroupUndoCommand.h"
#include "UBGraphicsTextItemUndoCommand.h"
#include "UBGraphicsPixmapItem.h"
#include "UBGraphicsSvgItem.h"
#include "UBGraphicsPolygonItem.h"
#include "UBGraphicsMediaItem.h"
#include "UBGraphicsWidgetItem.h"
#include "UBGraphicsPDFItem.h"
#include "UBGraphicsTextItem.h"
#include "UBGraphicsStrokesGroup.h"
#include "UBSelectionFrame.h"
#include "UBGraphicsItemZLevelUndoCommand.h"

#include "domain/UBGraphicsGroupContainerItem.h"

#include "UBGraphicsStroke.h"

#include "core/memcheck.h"


#define DEFAULT_Z_VALUE 0.0

qreal UBZLayerController::errorNumber = -20000001.0;

namespace
{
// One transient tool item per scene, never a document stroke. Only the active
// trail runs a timer; a stationary laser head does not continuously repaint.
class LaserPointerItem final : public QGraphicsObject
{
public:
    LaserPointerItem()
    {
        setObjectName(QStringLiteral("laserPointerEffect"));
        setAcceptedMouseButtons(Qt::NoButton);
        setAcceptHoverEvents(false);
        mClock.start();
        mFadeTimer.setParent(this);
        mFadeTimer.setObjectName(QStringLiteral("laserFadeTimer"));
        mFadeTimer.setInterval(16);
        mFadeTimer.setTimerType(Qt::PreciseTimer);
        QObject::connect(&mFadeTimer, &QTimer::timeout, this, [this] {
            if (!isVisible() || mSamples.size() <= 1) {
                mFadeTimer.stop();
                return;
            }
            const QRectF previousBounds = mBounds;
            prepareGeometryChange();
            prune(mClock.elapsed());
            updateBounds();
            update();
            invalidateViews(previousBounds);
            if (mSamples.size() <= 1) mFadeTimer.stop();
        });
    }

    QRectF boundingRect() const override { return mBounds; }

    void showAt(const QPointF& point, qreal diameter)
    {
        const qint64 now = mClock.elapsed();
        const QRectF previousBounds = mBounds;
        prepareGeometryChange();
        if (!isVisible() || !qFuzzyCompare(mRadius, diameter / 2)
                || (!mSamples.isEmpty() && now - mSamples.last().time > 120))
            mSamples.clear();
        mRadius = diameter / 2;
        prune(now);
        if (mSamples.isEmpty()
                || QLineF(mSamples.last().point, point).length() > diameter / 80) {
            mSamples.append({point, now});
            // Bound both memory and paint work, including high-rate tablets.
            if (mSamples.size() > 96) mSamples.remove(0, mSamples.size() - 96);
        }
        mHead = point;
        trimDistance();
        updateBounds();
        show();
        update();
        invalidateViews(previousBounds);
        if (mSamples.size() > 1 && !mFadeTimer.isActive()) mFadeTimer.start();
    }

    void clear()
    {
        const QRectF previousBounds = mBounds;
        mFadeTimer.stop();
        hide();
        prepareGeometryChange();
        mSamples.clear();
        mBounds = QRectF();
        invalidateViews(previousBounds);
    }

    void paint(QPainter* painter, const QStyleOptionGraphicsItem*, QWidget*) override
    {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        const qint64 now = mClock.elapsed();
        if (mSamples.size() > 1) {
            QVector<QPointF> left, right;
            QPainterPath centerline(mSamples.first().point);
            for (int i = 0; i < mSamples.size(); ++i) {
                const QPointF before = mSamples[qMax(0, i - 1)].point;
                const QPointF after = mSamples[qMin(i + 1, int(mSamples.size()) - 1)].point;
                const QPointF tangent = after - before;
                const qreal length = std::hypot(tangent.x(), tangent.y());
                const QPointF normal = length > 0.001
                        ? QPointF(-tangent.y() / length, tangent.x() / length) : QPointF(0, 1);
                const qreal fade = qBound(0.0,
                        1.0 - qreal(now - mSamples[i].time) / trailLifetime, 1.0);
                const qreal width = mRadius * 0.13 * fade;
                left.append(mSamples[i].point + normal * width);
                right.append(mSamples[i].point - normal * width);
                if (i > 0 && i < mSamples.size() - 1)
                    centerline.quadTo(mSamples[i].point,
                            (mSamples[i].point + mSamples[i + 1].point) / 2);
            }
            centerline.lineTo(mSamples.last().point);
            QPainterPath ribbon(left.first());
            for (int i = 1; i < left.size() - 1; ++i)
                ribbon.quadTo(left[i], (left[i] + left[i + 1]) / 2);
            ribbon.lineTo(left.last());
            ribbon.lineTo(right.last());
            for (int i = right.size() - 2; i > 0; --i)
                ribbon.quadTo(right[i], (right[i] + right[i - 1]) / 2);
            ribbon.lineTo(right.first());
            ribbon.closeSubpath();
            const qreal opacity = qBound(0.0,
                    1.0 - qreal(now - mSamples.last().time) / trailLifetime, 1.0);
            QLinearGradient tail(mSamples.first().point, mSamples.last().point);
            tail.setColorAt(0, QColor(255, 40, 58, 0));
            tail.setColorAt(0.5, QColor(255, 40, 58, qRound(70 * opacity)));
            tail.setColorAt(1, QColor(255, 40, 58, qRound(170 * opacity)));
            // Paint a single continuous ribbon, not overlapping round-capped
            // segments: joins cannot accumulate into a chain of bright dots.
            painter->setPen(QPen(QColor(255, 48, 64, qRound(22 * opacity)),
                    mRadius * 0.38, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter->setBrush(Qt::NoBrush);
            painter->drawPath(centerline);
            painter->setPen(Qt::NoPen);
            painter->setBrush(tail);
            painter->drawPath(ribbon);
        }
        QRadialGradient glow(mHead, mRadius);
        glow.setColorAt(0.0, QColor(255, 230, 232, 255));
        glow.setColorAt(0.18, QColor(255, 72, 84, 250));
        glow.setColorAt(0.40, QColor(255, 30, 48, 180));
        glow.setColorAt(1.0, QColor(255, 20, 40, 0));
        painter->setPen(Qt::NoPen);
        painter->setBrush(glow);
        painter->drawEllipse(mHead, mRadius, mRadius);
        painter->setBrush(QColor(255, 240, 242));
        painter->drawEllipse(mHead, mRadius * 0.10, mRadius * 0.10);
        painter->restore();
    }

private:
    struct Sample { QPointF point; qint64 time; };
    void invalidateViews(const QRectF& previousBounds)
    {
        if (!scene()) return;
        for (QGraphicsView* view : scene()->views()) {
            QRegion dirty;
            for (const QRectF& bounds : {previousBounds, mBounds}) {
                if (!bounds.isEmpty()) dirty += view->mapFromScene(bounds)
                        .boundingRect().adjusted(-3, -3, 3, 3)
                        .intersected(view->viewport()->rect());
            }
            if (!dirty.isEmpty()) view->viewport()->update(dirty);
        }
    }
    void prune(qint64 now)
    {
        while (mSamples.size() > 1 && now - mSamples.first().time >= trailLifetime)
            mSamples.removeFirst();
    }
    void trimDistance()
    {
        const qreal maximumLength = mRadius * 2.5; // about 50 logical pixels
        qreal length = 0;
        for (int i = mSamples.size() - 1; i > 0; --i) {
            const qreal segmentLength = QLineF(mSamples[i - 1].point, mSamples[i].point).length();
            if (length + segmentLength > maximumLength && segmentLength > 0) {
                const qreal ratio = (maximumLength - length) / segmentLength;
                const Sample clipped {mSamples[i].point + (mSamples[i - 1].point - mSamples[i].point) * ratio,
                        mSamples[i].time + qRound64((mSamples[i - 1].time - mSamples[i].time) * ratio)};
                mSamples.remove(0, i - 1);
                mSamples[0] = clipped;
                break;
            }
            length += segmentLength;
        }
    }
    void updateBounds()
    {
        QRectF bounds(mHead - QPointF(mRadius, mRadius), QSizeF(2 * mRadius, 2 * mRadius));
        for (const Sample& sample : mSamples)
            bounds |= QRectF(sample.point - QPointF(mRadius, mRadius), QSizeF(2 * mRadius, 2 * mRadius));
        mBounds = bounds;
    }
    static constexpr qint64 trailLifetime = 140;
    QElapsedTimer mClock;
    QTimer mFadeTimer;
    QVector<Sample> mSamples;
    QPointF mHead;
    qreal mRadius = 0;
    QRectF mBounds;
};

void updateEraserPreview(UBBoardView* view, const QRectF& previousRect, const QRectF& currentRect = QRectF())
{
    if (!view || !view->viewport()) return;

    QRegion dirtyRegion;
    const QRect viewportRect = view->viewport()->rect();
    for (const QRectF& rect : {previousRect, currentRect})
    {
        if (rect.isEmpty()) continue;
        // Include the antialiased outline in viewport (logical pixel) space,
        // independent of the board zoom and the screen's device pixel ratio.
        dirtyRegion += view->mapFromScene(rect).boundingRect()
                .adjusted(-4, -4, 4, 4).intersected(viewportRect);
    }
    // Invalidate both locations explicitly: relying only on the scene's
    // inferred dirty rectangles can leave pieces of the translucent circle
    // behind. Queued, local updates coalesce without repainting the full board
    // or re-entering painting from a high-frequency tablet/mouse event.
    if (!dirtyRegion.isEmpty()) view->viewport()->update(dirtyRegion);
}

bool containsImage(QGraphicsItem* item)
{
    if (item->type() == UBGraphicsPixmapItem::Type || item->type() == UBGraphicsSvgItem::Type) return true;
    for (auto* child : item->childItems()) if (containsImage(child)) return true;
    return false;
}

bool containsInk(QGraphicsItem* item)
{
    if (item->type() == UBGraphicsStrokesGroup::Type || item->type() == UBGraphicsPolygonItem::Type) return true;
    for (auto* child : item->childItems()) if (containsInk(child)) return true;
    return false;
}

void applyImageLayers(UBGraphicsScene* scene, const QVector<UBImageLayerPolicy::Entry>& entries)
{
    for (const auto& entry : entries) {
        if (entry.item->scene() != scene) continue;
        UBGraphicsItem::assignZValue(entry.item, entry.z);
        scene->notifyZChanged(entry.item, entry.z);
        if (entry.item->isSelected()) scene->setSelectedZLevel(entry.item);
    }
    scene->setModified(true);
    scene->update();
    scene->updateSelectionFrame();
}

class ImageLayerUndoCommand final : public UBUndoCommand
{
public:
    ImageLayerUndoCommand(std::shared_ptr<UBGraphicsScene> scene,
            QVector<UBImageLayerPolicy::Entry> before, QVector<UBImageLayerPolicy::Entry> after)
        : mScene(std::move(scene)), mBefore(std::move(before)), mAfter(std::move(after))
    { setText(QStringLiteral("调整图片图层")); }
    int getType() const override { return UBUndoType::undotype_GRAPHICITEMZVALUE; }
    void undo() override { applyImageLayers(mScene.get(), mBefore); }
    void redo() override { applyImageLayers(mScene.get(), mAfter); }
private:
    std::shared_ptr<UBGraphicsScene> mScene;
    QVector<UBImageLayerPolicy::Entry> mBefore, mAfter;
};
}

UBZLayerController::UBZLayerController(QGraphicsScene *scene) :
    mScene(scene)

{
    scopeMap.insert(itemLayerType::NoLayer,        ItemLayerTypeData( errorNumber, errorNumber));
    scopeMap.insert(itemLayerType::BackgroundItem, ItemLayerTypeData(-1000000.0, -1000000.0 ));
    // DEFAULT_Z_VALUE isn't used because it allows to easily identify new objects
    scopeMap.insert(itemLayerType::ObjectItem,     ItemLayerTypeData(-1000000.0,  DEFAULT_Z_VALUE - 1.0));
    scopeMap.insert(itemLayerType::DrawingItem,    ItemLayerTypeData( DEFAULT_Z_VALUE + 1.0, 1000000.0 ));
    scopeMap.insert(itemLayerType::ToolItem,       ItemLayerTypeData( 1000000.0,  1000100.0 ));
    scopeMap.insert(itemLayerType::CppTool,        ItemLayerTypeData( 1000100.0,  1000200.0 ));
    scopeMap.insert(itemLayerType::Curtain,        ItemLayerTypeData( 1000200.0,  1001000.0 ));
    scopeMap.insert(itemLayerType::Eraiser,        ItemLayerTypeData( 1001000.0,  1001100.0 ));
    scopeMap.insert(itemLayerType::Pointer,        ItemLayerTypeData( 1001100.0,  1001200.0 ));
    scopeMap.insert(itemLayerType::Cache,          ItemLayerTypeData( 1001300.0,  1001400.0 ));

    scopeMap.insert(itemLayerType::SelectedItem,   ItemLayerTypeData( 1001000.0,  1001000.0 ));
    scopeMap.insert(itemLayerType::SelectionFrame, ItemLayerTypeData( 1010000.0,  1010000.0 ));
}

qreal UBZLayerController::generateZLevel(itemLayerType::Enum key)
{

    if (!scopeMap.contains(key)) {
        qDebug() << "Number is out of layer scope";
        return errorNumber;
    }

    qreal result = scopeMap.value(key).curValue;
    qreal top = scopeMap.value(key).topLimit;
    qreal incrementalStep = scopeMap.value(key).incStep;

    result += incrementalStep;
    if (result >= top) {
        // If not only one variable presents in the scope, notify that values for scope are over
        if (scopeMap.value(key).topLimit != scopeMap.value(key).bottomLimit) {
            qDebug() << "new values are over for the scope" << key;
        }
        result = top - incrementalStep;
    }

    scopeMap[key].curValue = result;

    return result;
}
qreal UBZLayerController::generateZLevel(QGraphicsItem *item)
{
    qreal result = errorNumber;
    itemLayerType::Enum type = static_cast<itemLayerType::Enum>(item->data(UBGraphicsItemData::itemLayerType).toInt());

    if (validLayerType(type)) {
        result =  generateZLevel(type);
    }

    return result;
}

qreal UBZLayerController::changeZLevelTo(QGraphicsItem *item, moveDestination dest)
{
    itemLayerType::Enum curItemLayerType = typeForData(item);
    if (curItemLayerType == itemLayerType::NoLayer) {
        qDebug() << "item's layer is out of the scope. Can't implement z-layer changing operation";
        return errorNum();
    }

    //select only items wiht the same z-level as item's one and push it to sortedItems QMultiMap
    QMultiMap<qreal, QGraphicsItem*> sortedItems;
    if (mScene->items().count()) {
        foreach (QGraphicsItem *tmpItem, mScene->items()) {
            if (typeForData(tmpItem) == curItemLayerType) {
                sortedItems.insert(tmpItem->data(UBGraphicsItemData::ItemOwnZValue).toReal(), tmpItem);
            }
        }
    }

    //If only one item itself - do nothing, return it's z-value
    if (sortedItems.count() == 1 && sortedItems.first() == item) {
        qDebug() << "only one item exists in layer. Have nothing to change";
        return item->data(UBGraphicsItemData::ItemOwnZValue).toReal();
    }

#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
    QMultiMapIterator<qreal, QGraphicsItem*>iCurElement(sortedItems);
#else
    QMapIterator<qreal, QGraphicsItem*>iCurElement(sortedItems);
#endif

    if (dest == up)
    {
        qreal newZValue = item->data(UBGraphicsItemData::ItemOwnZValue).toReal() + 1;
        UBGraphicsItem::assignZValue(item, newZValue);
        shiftStoredZValue(item, newZValue);

        //show a human-readable zValue so the user can adapt his objects zvalues easily
        UBApplication::showMessage(QString::number(1000000 + newZValue));
    }
    else if (dest == top)
    {
        if (iCurElement.findNext(item)) {
            if (iCurElement.hasNext()) {
                UBGraphicsItem::assignZValue(item, generateZLevel(item));
            }
        }
    }
    else if (dest == down)
    {
        qreal newZValue = item->data(UBGraphicsItemData::ItemOwnZValue).toReal()-1;
        if (newZValue >= -999999.0)
        {
            UBGraphicsItem::assignZValue(item, newZValue);
            shiftStoredZValue(item, newZValue);

            //show a human-readable zValue so the user can adapt his objects zvalues easily
            UBApplication::showMessage(QString::number(1000000 + newZValue));
        }
        else
        {
            UBApplication::showMessage(tr("Bottom layer limit reached"));
        }
    }
    else if (dest == bottom)
    {
        iCurElement.toBack();
        if (iCurElement.findPrevious(item)) {
            if (iCurElement.hasPrevious()) {
                qreal oldz = item->data(UBGraphicsItemData::ItemOwnZValue).toReal();
                iCurElement.toFront();
                qreal nextZ = iCurElement.next().value()->data(UBGraphicsItemData::ItemOwnZValue).toReal();

                ItemLayerTypeData curItemLayerTypeData = scopeMap.value(curItemLayerType);

                //if we have some free space between lowest graphics item and layer's bottom bound,
                //insert element close to first element in layer
                if (nextZ > curItemLayerTypeData.bottomLimit + curItemLayerTypeData.incStep) {
                    qreal result = nextZ - curItemLayerTypeData.incStep;
                    UBGraphicsItem::assignZValue(item, result);
                } else {
                    UBGraphicsItem::assignZValue(item, nextZ);

                    bool doubleGap = false; //to detect if we can finish rundown since we can insert item to the free space

                    while (iCurElement.peekNext().value() != item) {
                        qreal curZ = iCurElement.value()->data(UBGraphicsItemData::ItemOwnZValue).toReal();
                        qreal curNextZ = iCurElement.peekNext().value()->data(UBGraphicsItemData::ItemOwnZValue).toReal();
                        if (curNextZ - curZ >= 2 * curItemLayerTypeData.incStep) {
                            UBGraphicsItem::assignZValue(iCurElement.value(), curZ + curItemLayerTypeData.incStep);
                            doubleGap = true;
                            break;
                        } else {
                            UBGraphicsItem::assignZValue(iCurElement.value(), curNextZ);
                            iCurElement.next();
                        }
                    }
                    if (!doubleGap) {

                        UBGraphicsItem::assignZValue(iCurElement.value(), oldz);

                        while (iCurElement.hasNext() && (iCurElement.peekNext().value()->data(UBGraphicsItemData::ItemOwnZValue).toReal() == oldz)) {
                            UBGraphicsItem::assignZValue(iCurElement.next().value(), oldz);
                        }
                    }
                }
            }
        }
    }


    //clear selection of the item and then select it again to activate selectionChangeProcessing()
    item->scene()->clearSelection();
    item->setSelected(true);

    foreach (QGraphicsItem *iitem, sortedItems.values()) {
        if (iitem)
            iitem != item ? qDebug() <<  "current value" << iitem->zValue() : qDebug() << "marked value" << QString::number(iitem->zValue(), 'f');
    }

    //Return new z value assigned to item
    
    // experimental
    item->setZValue(item->data(UBGraphicsItemData::ItemOwnZValue).toReal());

    return item->data(UBGraphicsItemData::ItemOwnZValue).toReal();
}

itemLayerType::Enum UBZLayerController::typeForData(QGraphicsItem *item) const
{
    itemLayerType::Enum result = static_cast<itemLayerType::Enum>(item->data(UBGraphicsItemData::itemLayerType).toInt());

    if (!scopeMap.contains(result)) {
        result = itemLayerType::NoLayer;
    }

    return result;
}

void UBZLayerController::setLayerType(QGraphicsItem *pItem, itemLayerType::Enum pNewType)
{
   pItem->setData(UBGraphicsItemData::itemLayerType, QVariant(pNewType));
}

void UBZLayerController::shiftStoredZValue(QGraphicsItem *item, qreal zValue)
{
    itemLayerType::Enum type = typeForData(item);

    if (validLayerType(type)) {
        ItemLayerTypeData typeData = scopeMap.value(type);
        if (typeData.curValue < zValue) {
            scopeMap[type].curValue = zValue;
        }
    }
}

/**
 * @brief Returns true if the zLevel is not used by any item on the scene, or false if so.
 */
bool UBZLayerController::zLevelAvailable(QGraphicsItem* item)
{
    foreach(QGraphicsItem* it, mScene->items())
    {
        if (item != it)
        {
            if (it->zValue() == item->zValue())
                return false;
        }
    }

    return true;
}

UBGraphicsScene::UBGraphicsScene(std::shared_ptr<UBDocumentProxy> document, bool enableUndoRedoStack)
    : mEraser(0)
    , mPointer(0)
    , mMarkerCircle(0)
    , mPenCircle(0)
    , mDocument(document)
    , mDarkBackground(false)
    , mPageBackground(UBPageBackground::plain)
    , mIsDesktopMode(false)
    , mZoomFactor(1)
    , mBackgroundObject(0)
    , mPreviousWidth(0)
    , mDistanceFromLastStrokePoint(0)
    , mInputDeviceIsPressed(false)
    , mTemporaryStraightLine(false)
    , mArcPolygonItem(0)
    , mRenderingContext(Screen)
    , mCurrentStroke(0)
    , mItemCount(0)
    , mUndoRedoStackEnabled(enableUndoRedoStack)
    , magniferControlViewWidget(0)
    , magniferDisplayViewWidget(0)
    , mZLayerController(new UBZLayerController(this))
    , mpLastPolygon(NULL)
    , mTempPolygon(NULL)
    , mShapeFillPreview(NULL)
    , mDrawWithCompass(false)
    , mCurrentPolygon(0)
    , mSelectionFrame(0)
    , mGraphicsCache(nullptr)
{
    UBCoreGraphicsScene::setObjectName("BoardScene");
    setProperty("borderlessPage", document ? document->metaData("borderlessPageDefault").toBool() : false);
    setItemIndexMethod(BspTreeIndex);

    setUuid(QUuid::createUuid());
    setDocument(document);
    createEraiser();
    createPointer();
    createMarkerCircle();
    createPenCircle();

    if (UBApplication::applicationController)
    {
        setViewState(SceneViewState(1,
            UBApplication::applicationController->initialHScroll(),
            UBApplication::applicationController->initialVScroll()));
    }

    mBackgroundGridSize = UBSettings::settings()->crossSize;
    mIntermediateLines = UBSettings::settings()->intermediateLines;

//    Just for debug. Do not delete please
//    connect(this, SIGNAL(selectionChanged()), this, SLOT(selectionChangedProcessing()));
    // The board binds only the active page to its stack. Prefetched pages
    // must not listen to selection changes on another page.
    connect(UBDrawingController::drawingController(), SIGNAL(stylusToolChanged(int,int)), this, SLOT(stylusToolChanged(int,int)));
    connect(UBDrawingController::drawingController(),
            &UBDrawingController::lineGeometryModeChanged, this,
            [this](int mode) {
        if (mode != UBDrawingController::PolygonGeometry)
            cancelPolygonDrawing();
    });
    connect(UBApplication::boardController, &UBBoardController::zoomChanged, this, &UBGraphicsScene::zoomChanged);
}

UBGraphicsScene::~UBGraphicsScene()
{
    // disconnect all consumers of this signal at once to speed-up deletion of scene
    disconnect(this, &UBGraphicsScene::zoomChanged, nullptr, nullptr);

    if (mCurrentStroke && mCurrentStroke->polygons().empty()){
        delete mCurrentStroke;
        mCurrentStroke = NULL;
    }

    if (mZLayerController)
        delete mZLayerController;
}

void UBGraphicsScene::selectionChangedProcessing()
{
    if (selectedItems().count()){
        UBApplication::showMessage("ZValue is " + QString::number(selectedItems().constFirst()->zValue(), 'f') + "own z value is "
                                   + QString::number(selectedItems().constFirst()->data(UBGraphicsItemData::ItemOwnZValue).toReal(), 'f'));

    }
}

bool UBGraphicsScene::inputDevicePress(const QPointF& scenePos, const qreal& pressure, Qt::KeyboardModifiers modifiers)
{
    bool accepted = false;

    UBDrawingController* drawingController = UBDrawingController::drawingController();
    if (drawingController->stylusTool() == UBStylusTool::Pointer)
    {
        showLaserPointer(scenePos);
        return true;
    }
    if (drawingController->stylusTool() == UBStylusTool::Line
            && drawingController->lineGeometryMode()
               == UBDrawingController::PolygonGeometry)
    {
        addPolygonVertex(scenePos);
        return true;
    }

    if (mInputDeviceIsPressed) {
        qWarning() << "scene received input device pressed, without input device release, muting event as input device move";
        accepted = inputDeviceMove(scenePos, pressure, modifiers);
    }
    else {
        mInputDeviceIsPressed = true;

        UBStylusTool::Enum currentTool = (UBStylusTool::Enum)UBDrawingController::drawingController()->stylusTool();
        mTemporaryStraightLine = currentTool == UBStylusTool::Pen && modifiers.testFlag(Qt::ShiftModifier);
        const bool straightLine = currentTool == UBStylusTool::Line || mTemporaryStraightLine;

        if (UBDrawingController::drawingController()->isDrawingTool()) {
            // -----------------------------------------------------------------
            // We fall here if we are using the Pen, the Marker or the Line tool
            // -----------------------------------------------------------------
            qreal width = 0;

            // delete current stroke, if not assigned to any polygon
            if (mCurrentStroke && mCurrentStroke->polygons().empty()){
                delete mCurrentStroke;
                mCurrentStroke = NULL;
            }

            // hide the marker preview circle
            if (currentTool == UBStylusTool::Marker)
                hideMarkerCircle();

            // hide the pen preview circle
            if (currentTool == UBStylusTool::Pen)
                hidePenCircle();

            // ---------------------------------------------------------------
            // Create a new Stroke. A Stroke is a collection of QGraphicsLines
            // ---------------------------------------------------------------
            mCurrentStroke = new UBGraphicsStroke(shared_from_this());

            if (!straightLine){
                // Handle the pressure
                width = UBDrawingController::drawingController()->currentToolWidth() * pressure;
            }
            else{
                // Ignore pressure for the line tool
                width = UBDrawingController::drawingController()->currentToolWidth();
            }

            width /= UBApplication::boardController->systemScaleFactor();
            width /= UBApplication::boardController->currentZoom();

            mAddedItems.clear();
            mRemovedItems.clear();

            if (UBDrawingController::drawingController()->activeRuler())
                UBDrawingController::drawingController()->activeRuler()->StartLine(scenePos, width);
            else {
                bool isLine = straightLine;
                QPointF pos = scenePos;

                if (isLine && isSnapping())
                {
                    pos += snap(scenePos);
                }

                moveTo(pos);
                if (currentTool == UBStylusTool::Line)
                    drawConfiguredLineTo(pos, width,
                            modifiers.testFlag(Qt::ShiftModifier));
                else
                    drawLineTo(pos, width, isLine);

                mCurrentStroke->addPoint(pos, width);
            }
            accepted = true;
        }
        else if (currentTool == UBStylusTool::Eraser) {
            mAddedItems.clear();
            mRemovedItems.clear();
            moveTo(scenePos);

            qreal eraserWidth = UBSettings::settings()->currentEraserWidth();
            eraserWidth /= UBApplication::boardController->systemScaleFactor();
            eraserWidth /= UBApplication::boardController->currentZoom();

            eraseLineTo(scenePos, eraserWidth);
            drawEraser(scenePos, mInputDeviceIsPressed);

            accepted = true;
        }
    }

    if (mCurrentStroke && mCurrentStroke->polygons().empty()){
        delete mCurrentStroke;
        mCurrentStroke = NULL;
    }

    return accepted;
}

bool UBGraphicsScene::inputDeviceMove(const QPointF& scenePos, const qreal& pressure, Qt::KeyboardModifiers modifiers)
{
    bool accepted = false;

    UBDrawingController *dc = UBDrawingController::drawingController();
    UBStylusTool::Enum currentTool = (UBStylusTool::Enum)dc->stylusTool();
    if (currentTool == UBStylusTool::Line
            && dc->lineGeometryMode() == UBDrawingController::PolygonGeometry)
    {
        updatePolygonPreview(scenePos);
        return polygonDrawingActive();
    }
    const bool straightLine = currentTool == UBStylusTool::Line || mTemporaryStraightLine;

    QPointF position = QPointF(scenePos);
    mCurrentPoint = position;

    if (currentTool == UBStylusTool::Pointer)
    {
        showLaserPointer(position);
        return true;
    }

    if (currentTool == UBStylusTool::Eraser)
    {
        drawEraser(position, mInputDeviceIsPressed);
        accepted = true;
    }

    else if (currentTool == UBStylusTool::Marker) {
        if (mInputDeviceIsPressed)
            hideMarkerCircle();
        else {
            drawMarkerCircle(position);
            accepted = true;
        }
    }

    else if (currentTool == UBStylusTool::Pen) {
        if (mInputDeviceIsPressed)
            hidePenCircle();
        else {
            drawPenCircle(position);
            accepted = true;
        }
    }

    if (mInputDeviceIsPressed)
    {
        if (dc->isDrawingTool())
        {
            qreal width = 0;

            if (!straightLine){
                // Handle the pressure
                width = dc->currentToolWidth() * qMax(pressure, 0.2);
            }else{
                // Ignore pressure for line tool
                width = dc->currentToolWidth();
            }

            width /= UBApplication::boardController->systemScaleFactor();
            width /= UBApplication::boardController->currentZoom();

            std::optional<QPointF> altPosition;

            if (straightLine || dc->activeRuler())
            {
                if (UBDrawingController::drawingController()->stylusTool() != UBStylusTool::Marker
                        && currentTool != UBStylusTool::Line)
                if(NULL != mpLastPolygon && NULL != mCurrentStroke && mAddedItems.size() > 0){
                    UBCoreGraphicsScene::removeItemFromDeletion(mpLastPolygon);
                    mAddedItems.remove(mpLastPolygon);
                    mCurrentStroke->remove(mpLastPolygon);
                    if (mCurrentStroke->polygons().empty()){
                        delete mCurrentStroke;
                        mCurrentStroke = NULL;
                    }
                    removeItem(mpLastPolygon);
                    mPreviousPolygonItems.removeAll(mpLastPolygon);
                }

                // ------------------------------------------------------------------------
                // Here we wanna make sure that the Line will 'grip' at multiples of
                // rotationAngleStep and propose a point as alternative snap point
                // ------------------------------------------------------------------------

                if (isSnapping())
                {
                    double step = UBSettings::settings()->rotationAngleStep->get().toDouble();
                    QLineF radius(mPreviousPoint, position);
                    qreal angle = radius.angle();
                    angle = qRound(angle / step) * step;
                    radius.setAngle(angle);
                    altPosition = radius.p2();
                }
            }

            if (!mCurrentStroke)
                mCurrentStroke = new UBGraphicsStroke(shared_from_this());

            if(dc->activeRuler()){
                dc->activeRuler()->DrawLine(position, width);
            }

            else if (straightLine) {
                if (isSnapping())
                {
                    // compute two proposals and compare the angle
                    QPointF gridSnapPoint;
                    position += snap(position, nullptr, altPosition, &gridSnapPoint);

                    if (position != gridSnapPoint)
                    {
                        const auto angle1 = QLineF{mPreviousPoint, position}.angle();
                        const auto angle2 = QLineF{mPreviousPoint, gridSnapPoint}.angle();

                        if (std::fmod(std::fabs(angle1 - angle2), 360.) < 0.01)
                        {
                            position = gridSnapPoint;
                        }
                    }
                }

                if (currentTool != UBStylusTool::Line
                        || dc->lineGeometryMode() == UBDrawingController::StraightLineGeometry)
                {
                    QLineF radius(mPreviousPoint, position);
                    auto angle = radius.angle();
                    QLineF viewRadius{UBApplication::boardController->controlView()->mapFromScene(radius.p1()),
                            UBApplication::boardController->controlView()->mapFromScene(radius.p2())};
                    QPoint offset = - viewRadius.p2().toPoint();
                    viewRadius.setLength(viewRadius.length() + 30);
                    offset += viewRadius.p2().toPoint();
                    UBApplication::boardController->setCursorFromAngle(angle, offset);
                }

                if (currentTool == UBStylusTool::Line)
                    drawConfiguredLineTo(position, width,
                            modifiers.testFlag(Qt::ShiftModifier));
                else
                    drawLineTo(position, width, true);
            }

            else {
                bool interpolate = false;

                if ((currentTool == UBStylusTool::Pen && UBSettings::settings()->boardInterpolatePenStrokes->get().toBool())
                    || (currentTool == UBStylusTool::Marker && UBSettings::settings()->boardInterpolateMarkerStrokes->get().toBool()))
                {
                    interpolate = true;
                }


                // Don't draw segments smaller than a certain length. This can help with performance
                // (less polygons to draw) but mostly with making the curve look smooth.

                qreal antiScaleRatio = 1./(UBApplication::boardController->systemScaleFactor() * UBApplication::boardController->currentZoom());
                qreal MIN_DISTANCE = 10*antiScaleRatio; // arbitrary. Move to settings if relevant.
                qreal distance = QLineF(mPreviousPoint, scenePos).length();

                mDistanceFromLastStrokePoint += distance;

                // Submit the finished part and the moving tip together. Painting
                // between these two changes can expose a partially built stroke.
                QRectF previewDirtyRect;
                if (mDistanceFromLastStrokePoint > MIN_DISTANCE) {
                    const auto newPoints = mCurrentStroke->addPoint(scenePos, width, interpolate);
                    if (newPoints.size() > 1) {
                        auto *part = curveToPolygonItem(newPoints);
                        addPolygonItemToCurrentStroke(part, false);
                        previewDirtyRect = part->sceneBoundingRect();
                        mPreviousPoint = newPoints.constLast().first;
                        mPreviousWidth = newPoints.constLast().second;
                    }
                    mDistanceFromLastStrokePoint = 0;
                }

                if (interpolate && !mCurrentStroke->points().isEmpty()) {
                    // The smoothed curve ends halfway to the latest sample.
                    // Keep the short line to the pointer in the same damage region.
                    if (mTempPolygon) {
                        previewDirtyRect |= mTempPolygon->sceneBoundingRect();
                        removeItem(mTempPolygon);
                        UBCoreGraphicsScene::deleteItem(mTempPolygon);
                    }
                    const auto tip = mCurrentStroke->points().constLast();
                    mTempPolygon = lineToPolygonItem(QLineF(tip.first, scenePos), tip.second, width);
                    addItem(mTempPolygon);
                    previewDirtyRect |= mTempPolygon->sceneBoundingRect();
                }
                repaintStrokePreview(previewDirtyRect);
            }
        }
        else if (currentTool == UBStylusTool::Eraser)
        {
            qreal eraserWidth = UBSettings::settings()->currentEraserWidth();
            eraserWidth /= UBApplication::boardController->systemScaleFactor();
            eraserWidth /= UBApplication::boardController->currentZoom();

            eraseLineTo(position, eraserWidth);
        }
        accepted = true;
    }

    return accepted;
}

bool UBGraphicsScene::inputDeviceRelease(int tool, Qt::KeyboardModifiers modifiers)
{
    bool accepted = false;

    if (tool < 0)
    {
        tool = UBDrawingController::drawingController()->stylusTool();
    }

    UBStylusTool::Enum currentTool = (UBStylusTool::Enum)tool;
    UBDrawingController *dc = UBDrawingController::drawingController();

    // Hover laser is not a document edit and releasing a button must not hide
    // it or update the document timestamp / undo history.
    if (currentTool == UBStylusTool::Pointer)
    {
        mInputDeviceIsPressed = false;
        mTemporaryStraightLine = false;
        return true;
    }

    if (dc->isDrawingTool(tool) || mDrawWithCompass)
    {
        if(mArcPolygonItem){

            UBGraphicsStrokesGroup* pStrokes = new UBGraphicsStrokesGroup();
            if (currentTool == UBStylusTool::Line
                    && dc->lineGeometryMode() == UBDrawingController::StraightLineGeometry)
                pStrokes->setEditableLine(mConfiguredStraightLine);

            // Add the arc
            mAddedItems.remove(mArcPolygonItem);
            removeItem(mArcPolygonItem);
            UBCoreGraphicsScene::removeItemFromDeletion(mArcPolygonItem);
            mArcPolygonItem->setStrokesGroup(pStrokes);
            pStrokes->addToGroup(mArcPolygonItem);

            // Add the center cross
            foreach(QGraphicsItem* item, mAddedItems){
                mAddedItems.remove(item);
                removeItem(item);
                UBCoreGraphicsScene::removeItemFromDeletion(item);
                UBGraphicsPolygonItem* pi = qgraphicsitem_cast<UBGraphicsPolygonItem*>(item);
                if (pi)
                    pi->setStrokesGroup(pStrokes);
                pStrokes->addToGroup(item);
            }

            mAddedItems.clear();
            mAddedItems << pStrokes;
            addItem(pStrokes);

            mDrawWithCompass = false;
        }
        else if (mCurrentStroke){
            if (mTempPolygon) {
                auto *tip = mTempPolygon;
                mTempPolygon = nullptr;
                // Include the rendered endpoint in the point list too. Otherwise
                // simplification rebuilds only up to the last Bezier midpoint.
                const QPointF end = tip->originalLine().p2();
                if (mCurrentStroke->points().constLast().first != end)
                    mCurrentStroke->addPoint(end, tip->originalWidth(), false);
                removeItem(tip);
                addPolygonItemToCurrentStroke(tip);
            }

            // replace the stroke by a simplified version of it
            if ((currentTool == UBStylusTool::Pen && !mTemporaryStraightLine && UBSettings::settings()->boardSimplifyPenStrokes->get().toBool())
                || (currentTool == UBStylusTool::Marker && UBSettings::settings()->boardSimplifyMarkerStrokes->get().toBool()))
            {
                simplifyCurrentStroke();
            }


            UBGraphicsStrokesGroup* pStrokes = new UBGraphicsStrokesGroup();

            // Closed geometric shapes may have a separately rendered fill.
            // Keep it in the same selectable/undoable group as the outline,
            // but do not attach it to the outline stroke: it is persisted as
            // a regular SVG polygon with its own opacity.
            if (mShapeFillPreview)
            {
                UBGraphicsPolygonItem* fill = mShapeFillPreview;
                mShapeFillPreview = nullptr;
                removeItem(fill);
                UBCoreGraphicsScene::removeItemFromDeletion(fill);
                fill->setStrokesGroup(pStrokes);
                pStrokes->addToGroup(fill);
            }

            // Remove the strokes that were just drawn here and replace them by a stroke item
            foreach(UBGraphicsPolygonItem* poly, mCurrentStroke->polygons()){
                mPreviousPolygonItems.removeAll(poly);
                removeItem(poly);
                UBCoreGraphicsScene::removeItemFromDeletion(poly);
                poly->setStrokesGroup(pStrokes);
                pStrokes->addToGroup(poly);
            }

            // TODO LATER : Generate well pressure-interpolated polygons and create the line group with them

            mAddedItems.clear();
            mAddedItems << pStrokes;
            addItem(pStrokes);

            if (mCurrentStroke->polygons().empty()){
                delete mCurrentStroke;
                mCurrentStroke = 0;
            }
            mCurrentPolygon = 0;
        }
    }

    if (mRemovedItems.size() > 0 || mAddedItems.size() > 0)
    {
        if (mUndoRedoStackEnabled) { //should be deleted after scene own undo stack implemented
            if (UBApplication::undoStack)
            {
                UBGraphicsItemUndoCommand* udcmd = new UBGraphicsItemUndoCommand(shared_from_this(), mRemovedItems, mAddedItems); //deleted by the undoStack
                UBApplication::undoStack->push(udcmd);
            }
        }

        mRemovedItems.clear();
        mAddedItems.clear();
        accepted = true;
    }

    mInputDeviceIsPressed = false;
    mTemporaryStraightLine = false;

    setDocumentUpdated();

    if (mCurrentStroke && mCurrentStroke->polygons().empty()){
        delete mCurrentStroke;
    }

    mCurrentStroke = NULL;
    return accepted;
}

void UBGraphicsScene::drawEraser(const QPointF &pPoint, bool pressed)
{
    if (mEraser) {
        const QRectF previousRect = mEraser->isVisible() ? mEraser->sceneBoundingRect() : QRectF();
        qreal eraserWidth = UBSettings::settings()->currentEraserWidth();
        eraserWidth /= UBApplication::boardController->systemScaleFactor();
        eraserWidth /= UBApplication::boardController->currentZoom();

        qreal eraserRadius = eraserWidth / 2;

    // TODO UB 4.x optimize - no need to do that every time we move it
        mEraser->setRect(QRectF(pPoint.x() - eraserRadius, pPoint.y() - eraserRadius, eraserWidth, eraserWidth));
        redrawEraser(pressed);
        updateEraserPreview(controlView(), previousRect, mEraser->sceneBoundingRect());
    }
}

void UBGraphicsScene::redrawEraser(bool pressed)
{
    if (mEraser) {
        QPen pen = mEraser->pen();

        if(pressed)
            pen.setStyle(Qt::SolidLine);
        else
            pen.setStyle(Qt::DotLine);

        mEraser->setPen(pen);
        mEraser->show();
    }
}

void UBGraphicsScene::hideEraser()
{
    if (!mEraser || !mEraser->isVisible()) return;

    const QRectF previousRect = mEraser->sceneBoundingRect();
    mEraser->hide();
    updateEraserPreview(controlView(), previousRect);
}

void UBGraphicsScene::drawPointer(const QPointF &pPoint, bool isFirstDraw)
{
    Q_UNUSED(isFirstDraw);
    if (!mPointer) return;
    qreal viewScale = 1;
    QGraphicsView* view = controlView();
    if (!view && !views().isEmpty()) view = views().first();
    if (view) {
        const QTransform transform = view->viewportTransform();
        viewScale = qMax(0.01, std::hypot(transform.m11(), transform.m12()));
    }
    const qreal diameter = qMax(4, UBSettings::pointerDiameter) / viewScale;
    static_cast<LaserPointerItem*>(mPointer)->showAt(pPoint, diameter);
}

void UBGraphicsScene::showLaserPointer(const QPointF& point, bool resetTrail)
{
    if (resetTrail) hideLaserPointer();
    mCurrentPoint = point;
    drawPointer(point);
}

void UBGraphicsScene::hideLaserPointer()
{
    if (mPointer) static_cast<LaserPointerItem*>(mPointer)->clear();
}

void UBGraphicsScene::drawMarkerCircle(const QPointF &pPoint)
{
    if (mMarkerCircle) {
        qreal markerDiameter = UBSettings::settings()->currentMarkerWidth();
        markerDiameter /= UBApplication::boardController->systemScaleFactor();
        markerDiameter /= UBApplication::boardController->currentZoom();
        qreal markerRadius = markerDiameter/2;

        mMarkerCircle->setRect(QRectF(pPoint.x() - markerRadius, pPoint.y() - markerRadius,
                                      markerDiameter, markerDiameter));
        mMarkerCircle->show();
    }

}

void UBGraphicsScene::drawPenCircle(const QPointF &pPoint)
{
    if (mPenCircle && UBSettings::settings()->showPenPreviewCircle->get().toBool() &&
        UBSettings::settings()->currentPenWidth() >= UBSettings::settings()->penPreviewFromSize->get().toInt()) {
        qreal penDiameter = UBSettings::settings()->currentPenWidth();
        penDiameter /= UBApplication::boardController->systemScaleFactor();
        penDiameter /= UBApplication::boardController->currentZoom();
        qreal penRadius = penDiameter/2;

        mPenCircle->setRect(QRectF(pPoint.x() - penRadius, pPoint.y() - penRadius,
                                      penDiameter, penDiameter));
        mPenCircle->show();
    }
    else
    {
        // Avoid leaving a stale preview behind after reducing the pen width.
        hidePenCircle();
    }

    if (!UBDrawingController::drawingController()->activeRuler())
    {
        // The coloured pencil is the pen tool's primary position indicator.
        // Keep it visible while hovering as well as while writing; the optional
        // circle above is only an additional width preview.
        if (controlView() && controlView()->viewport())
            controlView()->viewport()->setCursor(UBResources::resources()->penCursor);
    }
}

void UBGraphicsScene::hideMarkerCircle()
{
    if (mMarkerCircle) {
        mMarkerCircle->hide();
    }
}

void UBGraphicsScene::hidePenCircle()
{
    if (mPenCircle)
        mPenCircle->hide();
}

// call this function when user release mouse button in Magnifier mode
void UBGraphicsScene::DisposeMagnifierQWidgets()
{
    if(magniferControlViewWidget)
    {
        magniferControlViewWidget->hide();
        magniferControlViewWidget->setParent(0);
        delete magniferControlViewWidget;
        magniferControlViewWidget = NULL;
    }

    if(magniferDisplayViewWidget)
    {
        magniferDisplayViewWidget->hide();
        magniferDisplayViewWidget->setParent(0);
        delete magniferDisplayViewWidget;
        magniferDisplayViewWidget = NULL;
    }
    // some time have crash here on access to app (when call from destructor when close OpenBoard app)
    // so i just add try/catch section here
    try
    {
        UBApplication::app()->restoreOverrideCursor();
    }
    catch (...)
    {
    }

}

void UBGraphicsScene::moveTo(const QPointF &pPoint)
{
    mPreviousPoint = pPoint;
    mPreviousWidth = -1.0;
    mDistanceFromLastStrokePoint = 0;
    mPreviousPolygonItems.clear();
    mArcPolygonItem = 0;
    mDrawWithCompass = false;
}
void UBGraphicsScene::drawLineTo(const QPointF &pEndPoint, const qreal &pWidth, bool bLineStyle)
{
    drawLineTo(pEndPoint, pWidth, pWidth, bLineStyle);

}

void UBGraphicsScene::drawLineTo(const QPointF &pEndPoint, const qreal &startWidth, const qreal &endWidth, bool bLineStyle)
{
    if (mPreviousWidth == -1.0)
        mPreviousWidth = startWidth;

    qreal initialWidth = startWidth;
    if (initialWidth == endWidth)
        initialWidth = mPreviousWidth;

    QRectF previewDirtyRect;
    if (bLineStyle) {
        QSetIterator<QGraphicsItem*> itItems(mAddedItems);

        while (itItems.hasNext()) {
            QGraphicsItem* item = itItems.next();
            previewDirtyRect = previewDirtyRect.united(item->sceneBoundingRect());
            removeItem(item);
        }
        mAddedItems.clear();
    }

    UBGraphicsPolygonItem *polygonItem = lineToPolygonItem(QLineF(mPreviousPoint, pEndPoint), initialWidth, endWidth);
    addPolygonItemToCurrentStroke(polygonItem);

    if (bLineStyle) {
        previewDirtyRect = previewDirtyRect.united(polygonItem->sceneBoundingRect());
        repaintStrokePreview(previewDirtyRect);
    }

    if (!bLineStyle) {
        mPreviousPoint = pEndPoint;
        mPreviousWidth = endWidth;
    }
}

void UBGraphicsScene::drawCurve(const QList<QPair<QPointF, qreal> >& points)
{
    UBGraphicsPolygonItem* polygonItem = curveToPolygonItem(points);
    addPolygonItemToCurrentStroke(polygonItem);

    mPreviousPoint = points.last().first;
    mPreviousWidth = points.last().second;
}

void UBGraphicsScene::drawCurve(const QList<QPointF>& points, qreal startWidth, qreal endWidth)
{
    UBGraphicsPolygonItem* polygonItem = curveToPolygonItem(points, startWidth, endWidth);
    addPolygonItemToCurrentStroke(polygonItem);

    mPreviousWidth = endWidth;
    mPreviousPoint = points.last();
}

void UBGraphicsScene::addPolygonItemToCurrentStroke(UBGraphicsPolygonItem* polygonItem, bool repaint)
{
    if (!polygonItem->brush().isOpaque())
    {
        // -------------------------------------------------------------------------------------
        // Here we substract the polygons that are overlapping in order to keep the transparency
        // -------------------------------------------------------------------------------------
        for (int i = 0; i < mPreviousPolygonItems.size(); i++)
        {
            UBGraphicsPolygonItem* previous = mPreviousPolygonItems.value(i);
            polygonItem->subtract(previous);
        }
    }

    mpLastPolygon = polygonItem;
    mAddedItems.insert(polygonItem);

    // Here we add the item to the scene
    addItem(polygonItem);
    if (repaint)
        repaintStrokePreview(polygonItem->sceneBoundingRect());
    if (!mCurrentStroke)
        mCurrentStroke = new UBGraphicsStroke(shared_from_this());

    polygonItem->setStroke(mCurrentStroke);

    mPreviousPolygonItems.append(polygonItem);

}

void UBGraphicsScene::drawConfiguredLineTo(const QPointF& endPoint, qreal width,
        bool constrainAspectRatio)
{
    QRectF previewDirtyRect;

    // A configured line/shape can contain several polygons (all dashes or all
    // four sides). Remove the complete previous preview before rebuilding it.
    //
    // UBGraphicsPolygonItem owns the bookkeeping which detaches itself from
    // its UBGraphicsStroke in its destructor.  Removing it from the stroke
    // here first leaves the item's mStroke pointer intact; deleting the last
    // polygon then deletes the stroke a second time and leaves mCurrentStroke
    // dangling.  Let every polygon detach itself, and clear our non-owning
    // pointer after the whole previous preview has been destroyed.
    if (mCurrentStroke)
    {
        const QList<UBGraphicsPolygonItem*> oldPolygons = mCurrentStroke->polygons();
        foreach (UBGraphicsPolygonItem* polygon, oldPolygons)
        {
            if (!polygon)
                continue;

            previewDirtyRect = previewDirtyRect.united(polygon->sceneBoundingRect());
            mAddedItems.remove(polygon);
            mPreviousPolygonItems.removeAll(polygon);
            UBCoreGraphicsScene::removeItemFromDeletion(polygon);
            removeItem(polygon);
            delete polygon;
        }

        // On the initial mouse press the stroke exists but contains no polygon
        // yet; inputDevicePress() still has to add its first point to it.  Only
        // clear the pointer when an actual preview was destroyed (the final
        // polygon destructor then owns deletion of the now-empty stroke).
        if (!oldPolygons.isEmpty())
            mCurrentStroke = nullptr;
    }
    mpLastPolygon = nullptr;

    UBDrawingController* drawingController = UBDrawingController::drawingController();
    const UBDrawingController::LineGeometryMode geometry = drawingController->lineGeometryMode();
    QVector<QLineF> shapeSegments;
    QVector<QLineF> hiddenShapeSegments;
    QPolygonF closedPolygon;

    auto appendPolyline = [&shapeSegments](const QPolygonF& points) {
        for (int i = 1; i < points.size(); ++i)
        {
            if (QLineF(points.at(i - 1), points.at(i)).length() > 0.01)
                shapeSegments << QLineF(points.at(i - 1), points.at(i));
        }
    };

    auto appendClosedPolyline = [&appendPolyline](const QPolygonF& points) {
        if (points.isEmpty())
            return;
        QPolygonF outline = points;
        outline << points.first();
        appendPolyline(outline);
    };

    auto appendHiddenPolyline = [&hiddenShapeSegments](const QPolygonF& points) {
        for (int i = 1; i < points.size(); ++i)
        {
            if (QLineF(points.at(i - 1), points.at(i)).length() > 0.01)
                hiddenShapeSegments << QLineF(points.at(i - 1), points.at(i));
        }
    };

    auto ellipsePolygon = [](const QPointF& center, qreal radiusX,
            qreal radiusY, int segmentCount = 64) {
        QPolygonF points;
        const qreal fullCircle = 6.28318530717958647692;
        for (int i = 0; i < segmentCount; ++i)
        {
            const qreal angle = fullCircle * i / segmentCount;
            points << center + QPointF(radiusX * qCos(angle), radiusY * qSin(angle));
        }
        return points;
    };

    auto regularPolygon = [](const QRectF& bounds, int sideCount) {
        QPolygonF points;
        const QPointF center = bounds.center();
        const qreal radiusX = bounds.width() / 2.0;
        const qreal radiusY = bounds.height() / 2.0;
        const qreal fullCircle = 6.28318530717958647692;
        for (int i = 0; i < sideCount; ++i)
        {
            const qreal angle = -1.57079632679489661923
                    + fullCircle * i / sideCount;
            points << center + QPointF(radiusX * qCos(angle), radiusY * qSin(angle));
        }
        return points;
    };

    auto appendArrowHead = [&shapeSegments](const QPointF& start,
            const QPointF& tip, qreal headLength) {
        QLineF direction(start, tip);
        if (direction.length() <= 0.01)
            return;

        // Do not start from a null QLineF: setLength() cannot establish a
        // reliable direction for a zero-length line on every Qt version.
        QLineF first(tip, tip + QPointF(headLength, 0.0));
        first.setAngle(direction.angle() + 150.0);
        QLineF second(tip, tip + QPointF(headLength, 0.0));
        second.setAngle(direction.angle() - 150.0);
        shapeSegments << first << second;
    };

    if (geometry == UBDrawingController::StraightLineGeometry)
    {
        mConfiguredStraightLine = QLineF(mPreviousPoint, endPoint);
        shapeSegments << QLineF(mPreviousPoint, endPoint);
    }
    else if (geometry == UBDrawingController::CircleGeometry)
    {
        const qreal radius = QLineF(mPreviousPoint, endPoint).length();
        if (radius > 0.01)
            closedPolygon = ellipsePolygon(mPreviousPoint, radius, radius, 96);
    }
    else if (geometry != UBDrawingController::PolygonGeometry)
    {
        QPointF delta = endPoint - mPreviousPoint;
        if (constrainAspectRatio && geometry != UBDrawingController::ArrowGeometry
                && geometry != UBDrawingController::AxesGeometry
                && geometry != UBDrawingController::NumberLineGeometry)
        {
            const qreal side = qMax(qAbs(delta.x()), qAbs(delta.y()));
            const qreal signedWidth = delta.x() < 0.0 ? -side : side;
            const qreal signedHeight = delta.y() < 0.0 ? -side : side;
            delta = QPointF(signedWidth, signedHeight);
        }

        const bool lineBasedShape = geometry == UBDrawingController::ArrowGeometry
                || geometry == UBDrawingController::NumberLineGeometry;
        const bool validLineBasedShape = lineBasedShape
                && QLineF(mPreviousPoint, endPoint).length() > 0.01;
        const bool validBox = qAbs(delta.x()) > 0.01 && qAbs(delta.y()) > 0.01;
        if (validLineBasedShape || validBox)
        {
            const QRectF bounds(mPreviousPoint, mPreviousPoint + delta);
            const QRectF normalized = bounds.normalized();
            if (geometry == UBDrawingController::SquareGeometry)
            {
                closedPolygon << normalized.topLeft() << normalized.topRight()
                              << normalized.bottomRight() << normalized.bottomLeft();
            }
            else if (geometry == UBDrawingController::EllipseGeometry)
            {
                const QPointF center = normalized.center();
                const qreal radiusX = normalized.width() / 2.0;
                const qreal radiusY = normalized.height() / 2.0;
                const int segmentCount = 96;
                const qreal fullCircle = 6.28318530717958647692;
                for (int i = 0; i < segmentCount; ++i)
                {
                    const qreal angle = (fullCircle * i) / segmentCount;
                    closedPolygon << center + QPointF(radiusX * qCos(angle),
                            radiusY * qSin(angle));
                }
            }
            else if (geometry == UBDrawingController::TriangleGeometry)
            {
                closedPolygon << QPointF(normalized.center().x(), normalized.top())
                              << normalized.bottomRight() << normalized.bottomLeft();
            }
            else if (geometry == UBDrawingController::ArrowGeometry)
            {
                QLineF shaft(mPreviousPoint, endPoint);
                shapeSegments << shaft;
                const qreal headLength = qBound(12.0, shaft.length() * 0.18, 42.0);
                appendArrowHead(mPreviousPoint, endPoint, headLength);
            }
            else if (geometry == UBDrawingController::AxesGeometry)
            {
                const QPointF center = normalized.center();
                const QPointF left(normalized.left(), center.y());
                const QPointF right(normalized.right(), center.y());
                const QPointF top(center.x(), normalized.top());
                const QPointF bottom(center.x(), normalized.bottom());
                shapeSegments << QLineF(left, right) << QLineF(bottom, top);
                const qreal headLength = qBound(10.0,
                        qMin(normalized.width(), normalized.height()) * 0.10, 28.0);
                appendArrowHead(left, right, headLength);
                appendArrowHead(bottom, top, headLength);
            }
            else if (geometry == UBDrawingController::ParabolaGeometry)
            {
                QPolygonF curve;
                const bool opensUp = delta.y() >= 0.0;
                const int segmentCount = 80;
                for (int i = 0; i <= segmentCount; ++i)
                {
                    const qreal t = -1.0 + 2.0 * i / segmentCount;
                    const qreal x = normalized.center().x()
                            + t * normalized.width() / 2.0;
                    const qreal y = opensUp
                            ? normalized.bottom() - t * t * normalized.height()
                            : normalized.top() + t * t * normalized.height();
                    curve << QPointF(x, y);
                }
                appendPolyline(curve);
            }
            else if (geometry == UBDrawingController::HyperbolaGeometry)
            {
                QPolygonF firstBranch;
                QPolygonF secondBranch;
                const QPointF center = normalized.center();
                const qreal radiusX = normalized.width() / 2.0;
                const qreal radiusY = normalized.height() / 2.0;
                const int segmentCount = 48;
                const qreal minimumT = 0.18;
                for (int i = 0; i <= segmentCount; ++i)
                {
                    const qreal t = minimumT
                            + (1.0 - minimumT) * i / segmentCount;
                    const qreal x = radiusX * t;
                    const qreal y = radiusY * minimumT / t;
                    firstBranch << center + QPointF(x, -y);
                    secondBranch << center + QPointF(-x, y);
                }
                appendPolyline(firstBranch);
                appendPolyline(secondBranch);
            }
            else if (geometry == UBDrawingController::SineGeometry)
            {
                QPolygonF curve;
                const int segmentCount = 96;
                const qreal fullCircle = 6.28318530717958647692;
                for (int i = 0; i <= segmentCount; ++i)
                {
                    const qreal t = static_cast<qreal>(i) / segmentCount;
                    const qreal x = normalized.left() + t * normalized.width();
                    const qreal y = normalized.center().y()
                            - qSin(fullCircle * t) * normalized.height() / 2.0;
                    curve << QPointF(x, y);
                }
                appendPolyline(curve);
            }
            else if (geometry == UBDrawingController::NumberLineGeometry)
            {
                const QLineF axis(mPreviousPoint, endPoint);
                shapeSegments << axis;
                const qreal headLength = qBound(10.0, axis.length() * 0.07, 26.0);
                appendArrowHead(mPreviousPoint, endPoint, headLength);
                appendArrowHead(endPoint, mPreviousPoint, headLength);

                const qreal tickHalfLength = qBound(4.0,
                        axis.length() * 0.018, 10.0);
                const QPointF normal(-axis.dy() / axis.length(),
                        axis.dx() / axis.length());
                const int tickCount = 9;
                for (int i = 1; i <= tickCount; ++i)
                {
                    const QPointF position = axis.pointAt(
                            static_cast<qreal>(i) / (tickCount + 1));
                    shapeSegments << QLineF(position - normal * tickHalfLength,
                            position + normal * tickHalfLength);
                }
            }
            else if (geometry == UBDrawingController::ParallelogramGeometry)
            {
                const qreal skew = normalized.width() * 0.22;
                closedPolygon << QPointF(normalized.left() + skew, normalized.top())
                              << normalized.topRight()
                              << QPointF(normalized.right() - skew, normalized.bottom())
                              << normalized.bottomLeft();
            }
            else if (geometry == UBDrawingController::TrapezoidGeometry)
            {
                const qreal inset = normalized.width() * 0.20;
                closedPolygon << QPointF(normalized.left() + inset, normalized.top())
                              << QPointF(normalized.right() - inset, normalized.top())
                              << normalized.bottomRight() << normalized.bottomLeft();
            }
            else if (geometry == UBDrawingController::PentagonGeometry)
            {
                closedPolygon = regularPolygon(normalized, 5);
            }
            else if (geometry == UBDrawingController::HexagonGeometry)
            {
                closedPolygon = regularPolygon(normalized, 6);
            }
            else if (geometry == UBDrawingController::CubeGeometry
                    || geometry == UBDrawingController::CuboidGeometry)
            {
                QRectF solidBounds = normalized;
                if (geometry == UBDrawingController::CubeGeometry)
                {
                    const qreal side = qMin(normalized.width(), normalized.height());
                    solidBounds = QRectF(normalized.center().x() - side / 2.0,
                            normalized.center().y() - side / 2.0, side, side);
                }

                const qreal depth = qMin(solidBounds.width(), solidBounds.height()) * 0.22;
                const QPointF frontTopLeft(solidBounds.left(), solidBounds.top() + depth);
                const QPointF frontTopRight(solidBounds.right() - depth,
                        solidBounds.top() + depth);
                const QPointF frontBottomRight(solidBounds.right() - depth,
                        solidBounds.bottom());
                const QPointF frontBottomLeft(solidBounds.left(), solidBounds.bottom());
                const QPointF backTopLeft(solidBounds.left() + depth, solidBounds.top());
                const QPointF backTopRight(solidBounds.right(), solidBounds.top());
                const QPointF backBottomRight(solidBounds.right(),
                        solidBounds.bottom() - depth);
                const QPointF backBottomLeft(solidBounds.left() + depth,
                        solidBounds.bottom() - depth);

                closedPolygon << frontBottomLeft << frontTopLeft << backTopLeft
                              << backTopRight << backBottomRight << frontBottomRight;
                shapeSegments << QLineF(frontTopLeft, frontTopRight)
                              << QLineF(frontTopRight, frontBottomRight)
                              << QLineF(frontTopRight, backTopRight);
                hiddenShapeSegments << QLineF(backTopLeft, backBottomLeft)
                                    << QLineF(backBottomLeft, backBottomRight)
                                    << QLineF(frontBottomLeft, backBottomLeft);
            }
            else if (geometry == UBDrawingController::CylinderGeometry)
            {
                const qreal ellipseRadiusY = normalized.height() * 0.14;
                const qreal radiusX = normalized.width() / 2.0;
                const QPointF topCenter(normalized.center().x(),
                        normalized.top() + ellipseRadiusY);
                const QPointF bottomCenter(normalized.center().x(),
                        normalized.bottom() - ellipseRadiusY);
                const QPolygonF topEllipse = ellipsePolygon(topCenter, radiusX,
                        ellipseRadiusY);
                const QPolygonF bottomEllipse = ellipsePolygon(bottomCenter, radiusX,
                        ellipseRadiusY);
                closedPolygon << QPointF(normalized.left(), topCenter.y())
                              << QPointF(normalized.left(), bottomCenter.y());
                for (int i = bottomEllipse.size() / 2; i >= 0; --i)
                    closedPolygon << bottomEllipse.at(i);
                closedPolygon << QPointF(normalized.right(), topCenter.y());
                for (int i = topEllipse.size() - 1;
                     i >= topEllipse.size() / 2; --i)
                    closedPolygon << topEllipse.at(i);
                QPolygonF topFrontArc;
                QPolygonF bottomBackArc;
                for (int i = 0; i <= topEllipse.size() / 2; ++i)
                    topFrontArc << topEllipse.at(i);
                for (int i = bottomEllipse.size() / 2;
                     i < bottomEllipse.size(); ++i)
                    bottomBackArc << bottomEllipse.at(i);
                bottomBackArc << bottomEllipse.first();
                appendPolyline(topFrontArc);
                appendHiddenPolyline(bottomBackArc);
            }
            else if (geometry == UBDrawingController::ConeGeometry)
            {
                const QPointF apex(normalized.center().x(), normalized.top());
                const qreal ellipseRadiusY = normalized.height() * 0.12;
                const QPointF baseCenter(normalized.center().x(),
                        normalized.bottom() - ellipseRadiusY);
                const QPolygonF baseEllipse = ellipsePolygon(baseCenter,
                        normalized.width() / 2.0, ellipseRadiusY);
                closedPolygon << apex << QPointF(normalized.right(), baseCenter.y());
                for (int i = 0; i <= baseEllipse.size() / 2; ++i)
                    closedPolygon << baseEllipse.at(i);
                QPolygonF hiddenBaseArc;
                for (int i = baseEllipse.size() / 2; i < baseEllipse.size(); ++i)
                    hiddenBaseArc << baseEllipse.at(i);
                hiddenBaseArc << baseEllipse.first();
                appendHiddenPolyline(hiddenBaseArc);
            }
            else if (geometry == UBDrawingController::SphereGeometry)
            {
                const QPointF center = normalized.center();
                closedPolygon = ellipsePolygon(center, normalized.width() / 2.0,
                        normalized.height() / 2.0, 80);
                const QPolygonF latitude = ellipsePolygon(center,
                        normalized.width() / 2.0, normalized.height() * 0.14, 64);
                const QPolygonF longitude = ellipsePolygon(center,
                        normalized.width() * 0.14, normalized.height() / 2.0, 64);
                QPolygonF frontLatitude;
                QPolygonF backLatitude;
                QPolygonF frontLongitude;
                QPolygonF backLongitude;
                for (int i = 0; i <= latitude.size() / 2; ++i)
                    frontLatitude << latitude.at(i);
                for (int i = latitude.size() / 2; i < latitude.size(); ++i)
                    backLatitude << latitude.at(i);
                backLatitude << latitude.first();
                for (int i = longitude.size() / 4;
                     i <= longitude.size() * 3 / 4; ++i)
                    frontLongitude << longitude.at(i);
                for (int i = longitude.size() * 3 / 4;
                     i < longitude.size(); ++i)
                    backLongitude << longitude.at(i);
                for (int i = 0; i <= longitude.size() / 4; ++i)
                    backLongitude << longitude.at(i);
                appendPolyline(frontLatitude);
                appendPolyline(frontLongitude);
                appendHiddenPolyline(backLatitude);
                appendHiddenPolyline(backLongitude);
            }
            else if (geometry == UBDrawingController::PyramidGeometry)
            {
                const QPointF apex(normalized.center().x(), normalized.top());
                const QPointF baseLeft(normalized.left(), normalized.bottom() * 0.85
                        + normalized.top() * 0.15);
                const QPointF baseBack(normalized.center().x(), normalized.top()
                        + normalized.height() * 0.68);
                const QPointF baseRight(normalized.right(), baseLeft.y());
                const QPointF baseFront(normalized.center().x(), normalized.bottom());
                closedPolygon << apex << baseRight << baseFront << baseLeft;
                shapeSegments << QLineF(apex, baseFront);
                hiddenShapeSegments << QLineF(baseLeft, baseBack)
                                    << QLineF(baseBack, baseRight)
                                    << QLineF(apex, baseBack);
            }
            else if (geometry == UBDrawingController::TriangularPrismGeometry)
            {
                const qreal depthX = normalized.width() * 0.28;
                const qreal depthY = normalized.height() * 0.18;
                const QPointF frontTop(normalized.left() + normalized.width() * 0.35,
                        normalized.top() + depthY);
                const QPointF frontLeft(normalized.left(), normalized.bottom());
                const QPointF frontRight(normalized.right() - depthX,
                        normalized.bottom());
                const QPointF backTop(frontTop.x() + depthX, frontTop.y() - depthY);
                const QPointF backLeft(frontLeft.x() + depthX, frontLeft.y() - depthY);
                const QPointF backRight(frontRight.x() + depthX, frontRight.y() - depthY);
                closedPolygon << frontLeft << frontTop << backTop << backRight
                              << frontRight;
                shapeSegments << QLineF(frontTop, frontRight);
                hiddenShapeSegments << QLineF(backTop, backLeft)
                                    << QLineF(backLeft, backRight)
                                    << QLineF(frontLeft, backLeft);
            }
        }
    }

    if (!closedPolygon.isEmpty())
    {
        QPolygonF outline = closedPolygon;
        outline << closedPolygon.first();
        appendPolyline(outline);
        updateShapeFillPreview(closedPolygon);
    }
    else
    {
        clearShapeFillPreview();
    }

    if (!shapeSegments.isEmpty() || !hiddenShapeSegments.isEmpty())
    {
        const qreal safeWidth = qMax(width, 0.1);
        const bool userSelectedDashed = drawingController->linePattern()
                == UBDrawingController::DashedLinePattern;
        const qreal antiScale = 1.0
                / (UBApplication::boardController->systemScaleFactor()
                   * UBApplication::boardController->currentZoom());
        const qreal dashLength = 12.0 * antiScale;
        const qreal gapLength = 7.0 * antiScale;
        auto addStrokeSegment = [this, safeWidth, &previewDirtyRect](
                const QPointF& start, const QPointF& finish)
        {
            if (QLineF(start, finish).length() <= 0.01)
                return;
            UBGraphicsPolygonItem* polygonItem =
                    lineToPolygonItem(QLineF(start, finish), safeWidth, safeWidth);
            addPolygonItemToCurrentStroke(polygonItem, false);
            previewDirtyRect = previewDirtyRect.united(polygonItem->sceneBoundingRect());
        };

        auto drawSegmentList = [&addStrokeSegment, dashLength, gapLength,
                userSelectedDashed](const QVector<QLineF>& segments,
                                    bool forceDashed)
        {
            const bool dashed = forceDashed || userSelectedDashed;
            bool drawingDash = true;
            qreal patternRemaining = dashLength;
            for (const QLineF& sourceSegment : segments)
            {
                const QPointF segmentStart = sourceSegment.p1();
                const QPointF segmentEnd = sourceSegment.p2();
                const QLineF segment = sourceSegment;
                const qreal segmentLength = segment.length();
                if (segmentLength <= 0.01)
                    continue;

                if (!dashed)
                {
                    addStrokeSegment(segmentStart, segmentEnd);
                    continue;
                }

                qreal consumed = 0.0;
                while (consumed < segmentLength - 0.001)
                {
                    const qreal step = qMin(patternRemaining, segmentLength - consumed);
                    if (drawingDash)
                    {
                        const QPointF start = segment.pointAt(consumed / segmentLength);
                        const QPointF finish = segment.pointAt(
                                (consumed + step) / segmentLength);
                        addStrokeSegment(start, finish);
                    }

                    consumed += step;
                    patternRemaining -= step;
                    if (patternRemaining <= 0.001)
                    {
                        drawingDash = !drawingDash;
                        patternRemaining = drawingDash ? dashLength : gapLength;
                    }
                }
            }
        };

        drawSegmentList(shapeSegments, false);
        drawSegmentList(hiddenShapeSegments, true);
    }

    repaintStrokePreview(previewDirtyRect);
}

void UBGraphicsScene::updateShapeFillPreview(const QPolygonF& polygon)
{
    clearShapeFillPreview();

    UBDrawingController* drawingController = UBDrawingController::drawingController();
    if (!drawingController->shapeFillEnabled() || polygon.size() < 3)
        return;

    mShapeFillPreview = new UBGraphicsPolygonItem(polygon);
    QColor fillColor = drawingController->shapeFillColor();
    mShapeFillPreview->setColor(fillColor);
    mShapeFillPreview->setColorOnDarkBackground(fillColor);
    mShapeFillPreview->setColorOnLightBackground(fillColor);
    mShapeFillPreview->setData(UBGraphicsItemData::ItemLayerType,
            QVariant(UBItemLayerType::Graphic));
    // A live preview can sit directly under the pointer.  It must not become
    // Qt's mouse grabber because the next vertex rebuilds (and deletes) it
    // from inside the same mouse event.
    mShapeFillPreview->setAcceptedMouseButtons(Qt::NoButton);
    addItem(mShapeFillPreview);
}

void UBGraphicsScene::clearShapeFillPreview()
{
    if (!mShapeFillPreview)
        return;

    removeItem(mShapeFillPreview);
    UBCoreGraphicsScene::removeItemFromDeletion(mShapeFillPreview);
    delete mShapeFillPreview;
    mShapeFillPreview = nullptr;
}

bool UBGraphicsScene::polygonDrawingActive() const
{
    return !mPolygonVertices.isEmpty();
}

bool UBGraphicsScene::isPolygonPreviewItem(const QGraphicsItem* item) const
{
    if (!item || !polygonDrawingActive())
        return false;

    if (item == mShapeFillPreview)
        return true;

    for (const UBGraphicsPolygonItem* preview : std::as_const(mPolygonPreviewItems))
    {
        if (item == preview)
            return true;
    }

    return false;
}

void UBGraphicsScene::addPolygonVertex(const QPointF& scenePos)
{
    UBDrawingController* drawingController = UBDrawingController::drawingController();
    if (drawingController->lineGeometryMode() != UBDrawingController::PolygonGeometry)
        return;

    QPointF vertex = scenePos;
    if (isSnapping())
        vertex += snap(scenePos);

    mPolygonVertices << vertex;
    mPolygonHoverPoint = vertex;
    rebuildPolygonPreview(vertex, false);
}

void UBGraphicsScene::updatePolygonPreview(const QPointF& scenePos)
{
    if (!polygonDrawingActive())
        return;

    mPolygonHoverPoint = scenePos;
    rebuildPolygonPreview(scenePos, true);
}

void UBGraphicsScene::finishPolygonDrawing()
{
    if (mPolygonVertices.size() < 3)
    {
        cancelPolygonDrawing();
        return;
    }

    rebuildPolygonPreview(mPolygonVertices.constLast(), false);
    commitPolygonDrawing();
}

void UBGraphicsScene::cancelPolygonDrawing()
{
    clearPolygonPreview();
    mPolygonVertices.clear();
    mPolygonHoverPoint = QPointF();
}

void UBGraphicsScene::rebuildPolygonPreview(const QPointF& hoverPoint,
        bool includeHoverPoint)
{
    clearPolygonPreview();

    QPolygonF points;
    for (const QPointF& vertex : std::as_const(mPolygonVertices))
        points << vertex;
    if (includeHoverPoint && !points.isEmpty()
            && QLineF(points.constLast(), hoverPoint).length() > 0.01)
    {
        points << hoverPoint;
    }

    if (points.isEmpty())
        return;

    const qreal width = UBDrawingController::drawingController()->currentToolWidth()
            / UBApplication::boardController->systemScaleFactor()
            / UBApplication::boardController->currentZoom();
    const qreal safeWidth = qMax(width, 0.1);
    const bool dashed = UBDrawingController::drawingController()->linePattern()
            == UBDrawingController::DashedLinePattern;
    const qreal antiScale = 1.0
            / (UBApplication::boardController->systemScaleFactor()
               * UBApplication::boardController->currentZoom());
    const qreal dashLength = 12.0 * antiScale;
    const qreal gapLength = 7.0 * antiScale;

    auto addVisibleSegment = [this, safeWidth](const QPointF& start,
            const QPointF& finish) {
        if (QLineF(start, finish).length() <= 0.01)
            return;
        UBGraphicsPolygonItem* item = lineToPolygonItem(
                QLineF(start, finish), safeWidth, safeWidth);
        item->setAcceptedMouseButtons(Qt::NoButton);
        addItem(item);
        mPolygonPreviewItems << item;
    };

    auto addPatternedSegment = [=](const QPointF& start, const QPointF& finish) {
        const QLineF segment(start, finish);
        const qreal length = segment.length();
        if (length <= 0.01)
            return;
        if (!dashed)
        {
            addVisibleSegment(start, finish);
            return;
        }

        bool drawDash = true;
        qreal consumed = 0.0;
        while (consumed < length - 0.001)
        {
            const qreal step = qMin(drawDash ? dashLength : gapLength,
                    length - consumed);
            if (drawDash)
            {
                addVisibleSegment(segment.pointAt(consumed / length),
                        segment.pointAt((consumed + step) / length));
            }
            consumed += step;
            drawDash = !drawDash;
        }
    };

    if (points.size() == 1)
    {
        addVisibleSegment(points.first(), points.first() + QPointF(0.01, 0.0));
    }
    else
    {
        for (int i = 1; i < points.size(); ++i)
            addPatternedSegment(points.at(i - 1), points.at(i));

        if (points.size() >= 3)
            addPatternedSegment(points.constLast(), points.constFirst());
    }

    if (points.size() >= 3)
        updateShapeFillPreview(points);

    QRectF dirty;
    for (UBGraphicsPolygonItem* item : std::as_const(mPolygonPreviewItems))
        dirty = dirty.united(item->sceneBoundingRect());
    if (mShapeFillPreview)
        dirty = dirty.united(mShapeFillPreview->sceneBoundingRect());
    repaintStrokePreview(dirty);
}

void UBGraphicsScene::clearPolygonPreview()
{
    for (UBGraphicsPolygonItem* item : std::as_const(mPolygonPreviewItems))
    {
        if (!item)
            continue;
        removeItem(item);
        UBCoreGraphicsScene::removeItemFromDeletion(item);
        delete item;
    }
    mPolygonPreviewItems.clear();
    clearShapeFillPreview();
}

void UBGraphicsScene::commitPolygonDrawing()
{
    if (mPolygonPreviewItems.isEmpty())
    {
        cancelPolygonDrawing();
        return;
    }

    UBGraphicsStrokesGroup* group = new UBGraphicsStrokesGroup();

    if (mShapeFillPreview)
    {
        UBGraphicsPolygonItem* fill = mShapeFillPreview;
        mShapeFillPreview = nullptr;
        removeItem(fill);
        UBCoreGraphicsScene::removeItemFromDeletion(fill);
        fill->setAcceptedMouseButtons(Qt::AllButtons);
        fill->setStrokesGroup(group);
        group->addToGroup(fill);
    }

    for (UBGraphicsPolygonItem* item : std::as_const(mPolygonPreviewItems))
    {
        removeItem(item);
        UBCoreGraphicsScene::removeItemFromDeletion(item);
        item->setAcceptedMouseButtons(Qt::AllButtons);
        item->setStrokesGroup(group);
        group->addToGroup(item);
    }

    mPolygonPreviewItems.clear();
    mPolygonVertices.clear();
    mPolygonHoverPoint = QPointF();

    mAddedItems.clear();
    mRemovedItems.clear();
    mAddedItems << group;
    addItem(group);

    if (mUndoRedoStackEnabled && UBApplication::undoStack)
    {
        UBApplication::undoStack->push(new UBGraphicsItemUndoCommand(
                shared_from_this(), mRemovedItems, mAddedItems));
    }

    mAddedItems.clear();
    mRemovedItems.clear();
    setDocumentUpdated();
}

void UBGraphicsScene::repaintStrokePreview(const QRectF& sceneRect)
{
    UBBoardView* view = controlView();
    if (!view || !view->viewport() || sceneRect.isEmpty())
        return;

    // QGraphicsScene normally schedules an asynchronous update. During a fast
    // drag that update can be postponed until mouse release, making the stroke
    // appear all at once. Repaint only the small area around the live stroke so
    // the ink follows the pointer without forcing a costly full-screen redraw.
    QRect dirtyRect = view->mapFromScene(sceneRect).boundingRect().adjusted(-4, -4, 4, 4);
    dirtyRect = dirtyRect.intersected(view->viewport()->rect());
    view->repaintInk(dirtyRect);
}

void UBGraphicsScene::eraseLineTo(const QPointF &pEndPoint, const qreal &pWidth)
{
    const QLineF line(mPreviousPoint, pEndPoint);
    mPreviousPoint = pEndPoint;

    const QPolygonF eraserPolygon = UBGeometryUtils::lineToPolygon(line, pWidth);
    const QRectF eraserBoundingRect = eraserPolygon.boundingRect();

    QPainterPath eraserPath;
    eraserPath.addPolygon(eraserPolygon);

    // Get all the items that are intersecting with the eraser path, except the eraser itself
    QList<QGraphicsItem*> collidItems = items(eraserBoundingRect, Qt::IntersectsItemBoundingRect);
    collidItems.removeOne(mEraser);

    QList<UBGraphicsPolygonItem*> intersectedItems;

    typedef QList<QPolygonF> POLYGONSLIST;
    QList<POLYGONSLIST> intersectedPolygons;

    for(int i=0; i<collidItems.size(); i++)
    {
        UBGraphicsPolygonItem *pi = qgraphicsitem_cast<UBGraphicsPolygonItem*>(collidItems[i]);
        if(pi == NULL)
            continue;

        QPainterPath itemPainterPath;
        itemPainterPath.addPolygon(pi->sceneTransform().map(pi->polygon()));

        if (eraserPath.contains(itemPainterPath))
        {
            // Completely remove item
            intersectedItems << pi;
            intersectedPolygons << QList<QPolygonF>();
        }
        else if (eraserPath.intersects(itemPainterPath))
        {
            itemPainterPath.setFillRule(Qt::WindingFill);
            // reverse eraserPath so that it has the opposite orientation of the stroke
            // necessary for punching a hole with WindingFill rule
            QPainterPath newPath = itemPainterPath.subtracted(eraserPath.toReversed());
            intersectedItems << pi;
            intersectedPolygons << newPath.simplified().toFillPolygons(pi->sceneTransform().inverted());
        }
    }

    for(int i=0; i<intersectedItems.size(); i++)
    {
        // item which intersects with eraser
        UBGraphicsPolygonItem *intersectedPolygonItem = intersectedItems[i];

        if (!intersectedPolygons[i].empty())
        {
            // intersected polygons generated as QList<QPolygon> QPainterPath::toFillPolygons(),
            // so each intersectedPolygonItem has one or couple of QPolygons who should be removed from it.
            for(int j = 0; j < intersectedPolygons[i].size(); j++)
            {
                // create small polygon from couple of polygons to replace particular erased polygon
                UBGraphicsPolygonItem* polygonItem = new UBGraphicsPolygonItem(intersectedPolygons[i][j], intersectedPolygonItem->parentItem());

                intersectedPolygonItem->copyItemParameters(polygonItem);
                polygonItem->setNominalLine(false);
                polygonItem->setStroke(intersectedPolygonItem->stroke());
                if (intersectedPolygonItem->strokesGroup())
                {
                    polygonItem->setStrokesGroup(intersectedPolygonItem->strokesGroup());
                    intersectedPolygonItem->strokesGroup()->addToGroup(polygonItem);
                }
                mAddedItems << polygonItem;
            }
        }

        //remove full polygon item and replace it by a couple of polygons which create the same stroke without the part that intersects with the eraser
         mRemovedItems << intersectedPolygonItem;

        QTransform t;
        bool bApplyTransform = false;
        if (intersectedPolygonItem->strokesGroup())
        {
            if (intersectedPolygonItem->strokesGroup()->parentItem())
            {
                bApplyTransform = true;
                t = intersectedPolygonItem->sceneTransform();
            }
            intersectedPolygonItem->strokesGroup()->removeFromGroup(intersectedPolygonItem);
        }
        removeItem(intersectedPolygonItem);
        if (bApplyTransform)
            intersectedPolygonItem->setTransform(t);
    }

    if (!intersectedItems.empty())
        setModified(true);
}

void UBGraphicsScene::drawArcTo(const QPointF& pCenterPoint, qreal pSpanAngle)
{
    mDrawWithCompass = true;
    if (mArcPolygonItem)
    {
        mAddedItems.remove(mArcPolygonItem);
        removeItem(mArcPolygonItem);
        mArcPolygonItem = 0;
    }
    qreal penWidth = UBSettings::settings()->currentPenWidth();
    penWidth /= UBApplication::boardController->systemScaleFactor();
    penWidth /= UBApplication::boardController->currentZoom();

    mArcPolygonItem = arcToPolygonItem(QLineF(pCenterPoint, mPreviousPoint), pSpanAngle, penWidth);
    mArcPolygonItem->setFillRule(Qt::WindingFill);
    mArcPolygonItem->setStroke(mCurrentStroke);
    mAddedItems.insert(mArcPolygonItem);
    addItem(mArcPolygonItem);

    setDocumentUpdated();
}

void UBGraphicsScene::setBackground(bool pIsDark, UBPageBackground pBackground)
{
    bool needRepaint = false;

    if (mDarkBackground != pIsDark)
    {
        mDarkBackground = pIsDark;

        updateEraserColor();
        updateMarkerCircleColor();
        updatePenCircleColor();
        recolorAllItems();

        needRepaint = true;
    }

    if (mPageBackground != pBackground)
    {
        mPageBackground = pBackground;
        needRepaint = true;
    }

    if (needRepaint)
    {
        updateBackground();
    }
}

void UBGraphicsScene::setBackgroundZoomFactor(qreal zoom)
{
    mZoomFactor = zoom;
}


void UBGraphicsScene::setBackgroundGridSize(int pSize)
{
    if (pSize > 0) {
        mBackgroundGridSize = pSize;
        updateBackground();
    }
}

void UBGraphicsScene::setIntermediateLines(bool checked)
{
    mIntermediateLines = checked;
    updateBackground();
}

void UBGraphicsScene::setDrawingMode(bool bModeDesktop)
{
    mIsDesktopMode = bModeDesktop;
}

void UBGraphicsScene::recolorAllItems()
{
    QHash<QGraphicsView*, QGraphicsView::ViewportUpdateMode> previousUpdateModes;
    foreach(QGraphicsView* view, views())
    {
        previousUpdateModes.insert(view, view->viewportUpdateMode());
        view->setViewportUpdateMode(QGraphicsView::NoViewportUpdate);
    }

    bool currentIslight = isLightBackground();
    foreach (QGraphicsItem *item, items()) {
        if (item->type() == UBGraphicsStrokesGroup::Type) {
            UBGraphicsStrokesGroup *curGroup = static_cast<UBGraphicsStrokesGroup*>(item);
            QColor compareColor =  curGroup->color(currentIslight ? UBGraphicsStrokesGroup::colorOnDarkBackground
                                                                  : UBGraphicsStrokesGroup::colorOnLightBackground);

            if (curGroup->color() == compareColor) {
                QColor newColor = curGroup->color(!currentIslight ? UBGraphicsStrokesGroup::colorOnDarkBackground
                                                                  : UBGraphicsStrokesGroup::colorOnLightBackground);
                curGroup->setColor(newColor);
            }
        }

        if (item->type() == UBGraphicsTextItem::Type)
        {
            UBGraphicsTextItem *textItem = static_cast<UBGraphicsTextItem*>(item);
            textItem->recolor();
        }
    }

    foreach(QGraphicsView* view, views())
    {
        view->setViewportUpdateMode(previousUpdateModes.value(view));
    }
}

UBGraphicsPolygonItem* UBGraphicsScene::lineToPolygonItem(const QLineF &pLine, const qreal &pWidth)
{
    UBGraphicsPolygonItem *polygonItem = new UBGraphicsPolygonItem(pLine, pWidth);

    initPolygonItem(polygonItem);

    return polygonItem;
}


UBGraphicsPolygonItem* UBGraphicsScene::lineToPolygonItem(const QLineF &pLine, const qreal &pStartWidth, const qreal &pEndWidth)
{
    UBGraphicsPolygonItem *polygonItem = new UBGraphicsPolygonItem(pLine, pStartWidth, pEndWidth);

    initPolygonItem(polygonItem);

    return polygonItem;
}

void UBGraphicsScene::initPolygonItem(UBGraphicsPolygonItem* polygonItem)
{
    QColor colorOnDarkBG;
    QColor colorOnLightBG;

    if (UBDrawingController::drawingController()->stylusTool() == UBStylusTool::Marker)
    {
        colorOnDarkBG = UBApplication::boardController->markerColorOnDarkBackground();
        colorOnLightBG = UBApplication::boardController->markerColorOnLightBackground();
    }
    else // settings->stylusTool() == UBStylusTool::Pen + failsafe
    {
        colorOnDarkBG = UBApplication::boardController->penColorOnDarkBackground();
        colorOnLightBG = UBApplication::boardController->penColorOnLightBackground();
    }

    if (mDarkBackground)
    {
        polygonItem->setColor(colorOnDarkBG);
    }
    else
    {
        polygonItem->setColor(colorOnLightBG);
    }

    //polygonItem->setColor(QColor(rand()%256, rand()%256, rand()%256, polygonItem->brush().color().alpha()));

    polygonItem->setColorOnDarkBackground(colorOnDarkBG);
    polygonItem->setColorOnLightBackground(colorOnLightBG);

    polygonItem->setData(UBGraphicsItemData::ItemLayerType, QVariant(UBItemLayerType::Graphic));
}

UBGraphicsPolygonItem* UBGraphicsScene::arcToPolygonItem(const QLineF& pStartRadius, qreal pSpanAngle, qreal pWidth)
{
    QPolygonF polygon = UBGeometryUtils::arcToPolygon(pStartRadius, pSpanAngle, pWidth);

    return polygonToPolygonItem(polygon);
}

UBGraphicsPolygonItem* UBGraphicsScene::curveToPolygonItem(const QList<QPair<QPointF, qreal> >& points)
{
    QPolygonF polygon = UBGeometryUtils::curveToPolygon(points, false, true);

    return polygonToPolygonItem(polygon);

}

UBGraphicsPolygonItem* UBGraphicsScene::curveToPolygonItem(const QList<QPointF>& points, qreal startWidth, qreal endWidth)
{
    QPolygonF polygon = UBGeometryUtils::curveToPolygon(points, startWidth, endWidth);

    return polygonToPolygonItem(polygon);
}

void UBGraphicsScene::clearSelectionFrame()
{
    if (mSelectionFrame) {
        mSelectionFrame->setEnclosedItems(QList<QGraphicsItem*>());
    }
}

UBBoardView *UBGraphicsScene::controlView()
{
    UBBoardView *result = 0;
    foreach (QGraphicsView *view, views()) {
        if (view->objectName() == CONTROLVIEW_OBJ_NAME) {
            result = static_cast<UBBoardView*>(view);
        }
    }

    return result;
}

void UBGraphicsScene::notifyZChanged(QGraphicsItem *item, qreal zValue)
{
    mZLayerController->shiftStoredZValue(item, zValue);
}

void UBGraphicsScene::updateSelectionFrame()
{
    if (!mSelectionFrame) {
        mSelectionFrame = new UBSelectionFrame();
        bool sceneWasModified = isModified();
        addItem(mSelectionFrame);
        setModified(sceneWasModified);
    }

    QList<QGraphicsItem*> selItems = selectedItems();
    switch (selItems.count()) {
    case 0 : {
        mSelectionFrame->setVisible(false);
        mSelectionFrame->setEnclosedItems(selItems);
    } break;
    case 1: {
        mSelectionFrame->setVisible(false);
        mSelectionFrame->setEnclosedItems(QList<QGraphicsItem*>());

        UBGraphicsItemDelegate *itemDelegate = UBGraphicsItem::Delegate(selItems.first());
        if (itemDelegate)
        {
            itemDelegate->createControls();
            selItems.first()->setVisible(true);
            itemDelegate->showControls();
        }

    } break;
    default: {
        mSelectionFrame->setVisible(true);
        mSelectionFrame->setEnclosedItems(selItems);
    } break;
    }
}

void UBGraphicsScene::updateSelectionFrameWrapper(int)
{
    updateSelectionFrame();
}

UBGraphicsPolygonItem* UBGraphicsScene::polygonToPolygonItem(const QPolygonF pPolygon)
{
    UBGraphicsPolygonItem *polygonItem = new UBGraphicsPolygonItem(pPolygon);

    initPolygonItem(polygonItem);

    return polygonItem;
}

void UBGraphicsScene::hideTool()
{
    hideLaserPointer();
    hideEraser();
    hideMarkerCircle();
    hidePenCircle();
}

void UBGraphicsScene::leaveEvent(QEvent * event)
{
    Q_UNUSED(event);
    hideTool();
}

std::shared_ptr<UBGraphicsScene> UBGraphicsScene::sceneDeepCopy() const
{
    std::shared_ptr<UBGraphicsScene> copy = std::make_shared<UBGraphicsScene>(this->document(), this->mUndoRedoStackEnabled);

    copy->setBackground(this->isDarkBackground(), mPageBackground);
    copy->setBackgroundGridSize(mBackgroundGridSize);
    copy->setSceneRect(this->sceneRect());
    copy->setProperty("borderlessPage", property("borderlessPage"));

    if (this->mNominalSize.isValid())
        copy->setNominalSize(this->mNominalSize);

    foreach (auto item, items())
    {
        UBItem* ubItem = dynamic_cast<UBItem*>(item);

        // copy visible top-level items
        if (ubItem && item->isVisible() && !item->parentItem() && !isPolygonPreviewItem(item))
        {
            QGraphicsItem* cloneItem = nullptr;
            UBGraphicsGroupContainerItem* group = dynamic_cast<UBGraphicsGroupContainerItem*>(item);

            if (group)
            {
                UBGraphicsGroupContainerItem* groupCloned = group->deepCopyNoChildDuplication();
                groupCloned->resetTransform();
                groupCloned->setPos(0, 0);

                foreach (QGraphicsItem* childItem, group->childItems())
                {
                    UBItem* childUBItem = dynamic_cast<UBItem*>(childItem);
                    if (childUBItem)
                    {
                        UBItem* childUBItemCopy = childUBItem->deepCopy();
                        QGraphicsItem* copiedChild = dynamic_cast<QGraphicsItem*>(childUBItemCopy);
                        groupCloned->addToGroup(copiedChild);
                    }
                }

                bool locked = group->Delegate()->isLocked();

                if (locked)
                    groupCloned->setData(UBGraphicsItemData::ItemLocked, QVariant(true));

                groupCloned->setData(UBGraphicsItemData::ItemIsHiddenOnDisplay, QVariant(group->data(UBGraphicsItemData::ItemIsHiddenOnDisplay)));

                groupCloned->setTransform(QTransform::fromTranslate(group->pos().x(), group->pos().y()));
                groupCloned->setTransform(group->transform(), true);
                cloneItem = groupCloned;
            }
            else
            {
                cloneItem = dynamic_cast<QGraphicsItem*>(ubItem->deepCopy());
            }

            if (cloneItem)
            {
                copy->addItem(cloneItem);

                if (isBackgroundObject(item))
                    copy->setAsBackgroundObject(cloneItem);

                if (this->mTools.contains(item))
                    copy->mTools << cloneItem;
            }
        }
    }

    // TODO UB 4.7 ... complete all members ?

    return copy;
}

UBItem* UBGraphicsScene::deepCopy() const
{
    qWarning() << "UBGraphicsScene::deepCopy must not be called";
    return nullptr;
}

void UBGraphicsScene::clearContent(clearCase pCase)
{
    // An unfinished polygon is a preview, not an undoable annotation yet.
    // Drop both its items and vertices so moving the pointer cannot restore it.
    if ((pCase == clearItemsAndAnnotations || pCase == clearAnnotations)
            && polygonDrawingActive())
        cancelPolygonDrawing();

    QSet<QGraphicsItem*> removedItems;
    UBGraphicsItemUndoCommand::GroupDataTable groupsMap;

    switch (pCase) {
    case clearBackground :
        if(mBackgroundObject){
            removeItem(mBackgroundObject);
            removedItems << mBackgroundObject;
            mBackgroundObject = nullptr;
        }
        break;

    case clearItemsAndAnnotations :
    case clearItems :
    case clearAnnotations :
        foreach(QGraphicsItem* item, items()) {

            UBGraphicsGroupContainerItem *itemGroup = item->parentItem()
                                                      ? qgraphicsitem_cast<UBGraphicsGroupContainerItem*>(item->parentItem())
                                                      : 0;
            UBGraphicsItemDelegate *curDelegate = UBGraphicsItem::Delegate(item);
            if (!curDelegate) {
                continue;
            }

            bool isGroup = item->type() == UBGraphicsGroupContainerItem::Type;
            bool isStrokesGroup = item->type() == UBGraphicsStrokesGroup::Type;

            bool shouldDelete = false;
            switch (static_cast<int>(pCase)) {
            case clearAnnotations :
                shouldDelete = isStrokesGroup;
                break;
            case clearItems :
                shouldDelete = !isGroup && !isBackgroundObject(item) && !isStrokesGroup;
                break;
            case clearItemsAndAnnotations:
                shouldDelete = !isGroup && !isBackgroundObject(item);
                break;
            }

            if(shouldDelete) {
                if (itemGroup) {
                    itemGroup->removeFromGroup(item);

                    groupsMap.insert(itemGroup, UBGraphicsItem::getOwnUuid(item));
                    if (itemGroup->childItems().count() == 1) {
                        groupsMap.insert(itemGroup, UBGraphicsItem::getOwnUuid(itemGroup->childItems().constFirst()));
                        QGraphicsItem *lastItem = itemGroup->childItems().constFirst();
                        bool isSelected = itemGroup->isSelected();
                        itemGroup->destroy(false);
                        lastItem->setSelected(isSelected);
                    }
                    itemGroup->Delegate()->update();
                }

                curDelegate->remove(false);
                removedItems << item;
            }
        }
        break;
    }

    // force refresh, QT is a bit lazy and take a lot of time (nb item ^2 ?) to trigger repaint
    update(sceneRect());

    if (mUndoRedoStackEnabled && !removedItems.isEmpty()) {
        UBGraphicsItemUndoCommand* uc = new UBGraphicsItemUndoCommand(shared_from_this(), removedItems, QSet<QGraphicsItem*>(), groupsMap);
        UBApplication::undoStack->push(uc);
    }

    if (pCase == clearBackground) {
        mBackgroundObject = 0;
    }

    setDocumentUpdated();
    refreshContentViews();
}

void UBGraphicsScene::refreshContentViews()
{
    updateSelectionFrame();
    // Null invalidates all layers, including areas outside nominal paper and
    // item bounds on the unbounded canvas. Do not wait for a wheel/expose.
    invalidate(QRectF(), QGraphicsScene::AllLayers);
    for (QGraphicsView* view : views())
    {
        QWidget* viewport = view->viewport();
        if (!viewport || !viewport->isVisible())
            continue;
        view->resetCachedContent();
        viewport->repaint();
        // Coalesced follow-up after Qt commits deferred item geometry.
        // No event pumping/reentrancy and no per-frame repaint timer.
        viewport->update();
    }
}

void UBGraphicsScene::saveWidgetSnapshots()
{
    foreach (auto item, items())
    {
        if (item->type() == UBGraphicsItemType::GraphicsWidgetItemType)
        {
            UBGraphicsWidgetItem* widget = qgraphicsitem_cast<UBGraphicsWidgetItem *>(item);
            widget->takeSnapshot();
            widget->saveSnapshot();
        }
    }

}

UBGraphicsPixmapItem* UBGraphicsScene::addPixmap(const QPixmap& pPixmap, QGraphicsItem* replaceFor, const QPointF& pPos, qreal pScaleFactor, bool pUseAnimation, bool useProxyForDocumentPath)
{
    // create PNG data from pixmap
    QBuffer buffer;
    pPixmap.save(&buffer, "png");

    return addImage(buffer.data(), replaceFor, pPos, pScaleFactor, pUseAnimation, useProxyForDocumentPath);
}

UBGraphicsPixmapItem* UBGraphicsScene::addImage(QByteArray pData, QGraphicsItem* replaceFor, const QPointF& pPos, qreal pScaleFactor, bool pUseAnimation, bool useProxyForDocumentPath)
{
    QBuffer buffer(&pData);
    QImageReader imageReader(&buffer);
    imageReader.setAutoTransform(true);
    QString format = imageReader.format();
    QImage img = imageReader.read();
    QPixmap pixmap = QPixmap::fromImage(img);

    UBGraphicsPixmapItem* pixmapItem = new UBGraphicsPixmapItem();

    pixmapItem->setFlag(QGraphicsItem::ItemIsMovable, true);
    pixmapItem->setFlag(QGraphicsItem::ItemIsSelectable, true);

    pixmapItem->setPixmap(pixmap);

    QPointF half(pixmap.width() * pScaleFactor / 2, pixmap.height()  * pScaleFactor / 2);
    pixmapItem->setPos(pPos - half);

    addItem(pixmapItem);
    arrangeImage(pixmapItem, UBImageLayerPolicy::BelowInk, false);

    if (mUndoRedoStackEnabled) { //should be deleted after scene own undo stack implemented
        UBGraphicsItemUndoCommand* uc = new UBGraphicsItemUndoCommand(shared_from_this(), replaceFor, pixmapItem);
        UBApplication::undoStack->push(uc);
    }

    pixmapItem->setTransform(QTransform::fromScale(pScaleFactor, pScaleFactor), true);

    if (pUseAnimation)
    {
        pixmapItem->setOpacity(0);

        QPropertyAnimation *animation = new QPropertyAnimation(pixmapItem, "opacity");
        animation->setDuration(1000);
        animation->setStartValue(0.0);
        animation->setEndValue(1.0);

        animation->start();
    }

    pixmapItem->show();
    setDocumentUpdated();

    QString documentPath;
    if(useProxyForDocumentPath)
        documentPath = this->document()->persistencePath();
    else
        documentPath = UBApplication::boardController->selectedDocument()->persistencePath();

    if (format != "png")
    {
        // provide compatibility with OpenBoard < 1.7.0 which uses 'contains("png")' as image indicator
        format = "png." + format;
    }

    QString fileName = UBPersistenceManager::imageDirectory + "/" + pixmapItem->uuid().toString() + "." + format;

    QString path = documentPath + "/" + fileName;

    if (!QFile::exists(path))
    {
        QDir dir;
        dir.mkdir(documentPath + "/" + UBPersistenceManager::imageDirectory);
        QFile file(path);

        if (file.open(QFile::WriteOnly))
        {
            file.write(pData);
            file.close();
        }
    }

    return pixmapItem;
}

void UBGraphicsScene::textUndoCommandAdded(UBGraphicsTextItem *textItem)
{
    if (mUndoRedoStackEnabled) { //should be deleted after scene own undo stack implemented
        UBGraphicsTextItemUndoCommand* uc = new UBGraphicsTextItemUndoCommand(textItem);
        UBApplication::undoStack->push(uc);
    }
}
UBGraphicsMediaItem* UBGraphicsScene::addMedia(const QUrl& pMediaFileUrl, bool shouldPlayAsap, const QPointF& pPos)
{
    qDebug() << pMediaFileUrl.toLocalFile();
    if (!QFile::exists(pMediaFileUrl.toLocalFile()))
    if (!QFile::exists(pMediaFileUrl.toString()))
        return NULL;

    UBGraphicsMediaItem * mediaItem = UBGraphicsMediaItem::createMediaItem(pMediaFileUrl);

    if (mediaItem)
    {
        connect(UBApplication::boardController, SIGNAL(activeSceneChanged()), mediaItem, SLOT(activeSceneChanged()));

        mediaItem->setPos(pPos);

        mediaItem->setFlag(QGraphicsItem::ItemIsMovable, true);
        mediaItem->setFlag(QGraphicsItem::ItemIsSelectable, true);

        addItem(mediaItem);

        mediaItem->show();

        if (mUndoRedoStackEnabled) { //should be deleted after scene own undo stack implemented
            UBGraphicsItemUndoCommand* uc = new UBGraphicsItemUndoCommand(shared_from_this(), 0, mediaItem);
            UBApplication::undoStack->push(uc);
        }

        if (shouldPlayAsap)
            mediaItem->play();
    }

    setDocumentUpdated();

    return mediaItem;
}

UBGraphicsMediaItem* UBGraphicsScene::addVideo(const QUrl& pVideoFileUrl, bool shouldPlayAsap, const QPointF& pPos)
{
   return addMedia(pVideoFileUrl, shouldPlayAsap, pPos);
}

UBGraphicsMediaItem* UBGraphicsScene::addAudio(const QUrl& pAudioFileUrl, bool shouldPlayAsap, const QPointF& pPos)
{
   return addMedia(pAudioFileUrl, shouldPlayAsap, pPos);
}

UBGraphicsWidgetItem* UBGraphicsScene::addWidget(const QUrl& pWidgetUrl, const QPointF& pPos)
{
    int widgetType = UBGraphicsWidgetItem::widgetType(pWidgetUrl);

    if(widgetType == UBWidgetType::Apple) // NOTE @letsfindaway obsolete
    {
        return addAppleWidget(pWidgetUrl, pPos);
    }
    else if(widgetType == UBWidgetType::W3C)
    {
        return addW3CWidget(pWidgetUrl, pPos);
    }
    else
    {
        qDebug() << "UBGraphicsScene::addWidget: Unknown widget Type";
        return 0;
    }
}

// NOTE @letsfindaway obsolete
UBGraphicsAppleWidgetItem* UBGraphicsScene::addAppleWidget(const QUrl& pWidgetUrl, const QPointF& pPos)
{
    UBGraphicsAppleWidgetItem *appleWidget = new UBGraphicsAppleWidgetItem(pWidgetUrl);

    addGraphicsWidget(appleWidget, pPos);

    return appleWidget;
}

UBGraphicsW3CWidgetItem* UBGraphicsScene::addW3CWidget(const QUrl& pWidgetUrl, const QPointF& pPos)
{
    UBGraphicsW3CWidgetItem *w3CWidget = new UBGraphicsW3CWidgetItem(pWidgetUrl, 0);

    addGraphicsWidget(w3CWidget, pPos);

    return w3CWidget;
}

void UBGraphicsScene::addGraphicsWidget(UBGraphicsWidgetItem* graphicsWidget, const QPointF& pPos)
{
    graphicsWidget->setFlag(QGraphicsItem::ItemIsSelectable, true);

    addItem(graphicsWidget);

    qreal ssf = 1 / UBApplication::boardController->systemScaleFactor();

    graphicsWidget->setTransform(QTransform::fromScale(ssf, ssf), true);

    graphicsWidget->setPos(QPointF(pPos.x() - graphicsWidget->boundingRect().width() / 2,
        pPos.y() - graphicsWidget->boundingRect().height() / 2));

    if (graphicsWidget->canBeContent())
    {
        graphicsWidget->loadMainHtml();

        graphicsWidget->setSelected(true);
        if (mUndoRedoStackEnabled) { //should be deleted after scene own undo stack implemented
            UBGraphicsItemUndoCommand* uc = new UBGraphicsItemUndoCommand(shared_from_this(), 0, graphicsWidget);
            UBApplication::undoStack->push(uc);
        }

        setDocumentUpdated();
    }
    else
    {
        UBApplication::boardController->moveGraphicsWidgetToControlView(graphicsWidget);
    }

    UBApplication::boardController->controlView()->setFocus();
}


UBGraphicsGroupContainerItem *UBGraphicsScene::createGroup(QList<QGraphicsItem *> items)
{
    UBGraphicsGroupContainerItem *groupItem = new UBGraphicsGroupContainerItem();

    addItem(groupItem);
    foreach (QGraphicsItem *item, items) {
        if (item->type() == UBGraphicsGroupContainerItem::Type) {
            QList<QGraphicsItem*> childItems = item->childItems();
            UBGraphicsGroupContainerItem *currentGroup = dynamic_cast<UBGraphicsGroupContainerItem*>(item);
            if (currentGroup) {
                currentGroup->destroy();
            }
            foreach (QGraphicsItem *chItem, childItems) {
                groupItem->addToGroup(chItem);
            }
        } else {
            groupItem->addToGroup(item);
        }
    }

    groupItem->setVisible(true);
    groupItem->setFocus();

    if (mUndoRedoStackEnabled) { //should be deleted after scene own undo stack implemented
        UBGraphicsItemGroupUndoCommand* uc = new UBGraphicsItemGroupUndoCommand(shared_from_this(), groupItem);
        UBApplication::undoStack->push(uc);
    }

    setDocumentUpdated();

    return groupItem;
}

void UBGraphicsScene::addGroup(UBGraphicsGroupContainerItem *groupItem)
{
    addItem(groupItem);

    groupItem->setVisible(true);
    groupItem->setFocus();

    if (groupItem->uuid().isNull()) {
        groupItem->setUuid(QUuid::createUuid());
    }

    if (mUndoRedoStackEnabled) { //should be deleted after scene own undo stack implemented
        UBGraphicsItemUndoCommand* uc = new UBGraphicsItemUndoCommand(shared_from_this(), 0, groupItem);
        UBApplication::undoStack->push(uc);
    }

    setDocumentUpdated();
}

UBGraphicsSvgItem* UBGraphicsScene::addSvg(const QUrl& pSvgFileUrl, const QPointF& pPos, const QByteArray pData)
{
    QString path = pSvgFileUrl.toLocalFile();

    UBGraphicsSvgItem *svgItem;
    if (pData.isNull())
        svgItem = new UBGraphicsSvgItem(path);
    else
        svgItem = new UBGraphicsSvgItem(pData);

    svgItem->setFlag(QGraphicsItem::ItemIsMovable, true);
    svgItem->setFlag(QGraphicsItem::ItemIsSelectable, true);

    qreal sscale = 1 / UBApplication::boardController->systemScaleFactor();
    svgItem->setTransform(QTransform::fromScale(sscale, sscale), true);

    QPointF half(svgItem->boundingRect().width() / 2, svgItem->boundingRect().height() / 2);
    svgItem->setPos(pPos - half);
    svgItem->show();

    addItem(svgItem);
    arrangeImage(svgItem, UBImageLayerPolicy::BelowInk, false);

    if (mUndoRedoStackEnabled) { //should be deleted after scene own undo stack implemented
        UBGraphicsItemUndoCommand* uc = new UBGraphicsItemUndoCommand(shared_from_this(), 0, svgItem);
        UBApplication::undoStack->push(uc);
    }

    setDocumentUpdated();

    QString documentPath = UBApplication::boardController->selectedDocument()->persistencePath();

    QString fileName = UBPersistenceManager::imageDirectory + "/" + svgItem->uuid().toString() + ".svg";

    QString completePath = documentPath + "/" + fileName;

    if (!QFile::exists(completePath))
    {
        QDir dir;
        dir.mkdir(documentPath + "/" + UBPersistenceManager::imageDirectory);

        QFile file(completePath);
        if (!file.open(QIODevice::WriteOnly))
        {
            qWarning() << "cannot open file for writing embeded svg content " << completePath;
            return NULL;
        }

        file.write(svgItem->fileData());
        file.close();
    }

    return svgItem;
}

UBGraphicsTextItem* UBGraphicsScene::addText(const QString& pString, const QPointF& pTopLeft)
{
    return addTextWithFont(pString, pTopLeft, UBSettings::settings()->fontPixelSize()
            , UBSettings::settings()->fontFamily(), UBSettings::settings()->isBoldFont()
            , UBSettings::settings()->isItalicFont());
}

UBGraphicsTextItem* UBGraphicsScene::addTextWithFont(const QString& pString, const QPointF& pTopLeft
            , int pointSize, const QString& fontFamily, bool bold, bool italic)
{
    UBGraphicsTextItem *textItem = new UBGraphicsTextItem();
    textItem->setPlainText(pString);

    QFont font = textItem->font();

    if (fontFamily == "")
    {
        font = QFont(UBSettings::settings()->fontFamily());
    }
    else
    {
        font = QFont(fontFamily);
    }

    if (pointSize < 1)
    {
        font.setPixelSize(UBSettings::settings()->fontPixelSize());
    }
    else
    {
        font.setPointSize(pointSize);
    }

    font.setBold(bold);
    font.setItalic(italic);
    textItem->setFont(font);

    QFontMetrics fi(font);
    QRect br = fi.boundingRect(pString);

    textItem->setTextWidth(qMax((qreal)br.width() + 50, (qreal)200));
    textItem->setTextHeight(br.height());

    addItem(textItem);

    textItem->setPos(pTopLeft);

    textItem->show();

    if (mUndoRedoStackEnabled) { //should be deleted after scene own undo stack implemented
        UBGraphicsItemUndoCommand* uc = new UBGraphicsItemUndoCommand(shared_from_this(), 0, textItem);
        UBApplication::undoStack->push(uc);
    }

    connect(textItem, SIGNAL(textUndoCommandAdded(UBGraphicsTextItem*)), this, SLOT(textUndoCommandAdded(UBGraphicsTextItem*)));

    textItem->setSelected(true);
    textItem->setFocus();

    setDocumentUpdated();

    return textItem;
}

UBGraphicsTextItem *UBGraphicsScene::addTextHtml(const QString &pString, const QPointF& pTopLeft)
{
    UBGraphicsTextItem *textItem = new UBGraphicsTextItem();

    textItem->setPlainText("");
    textItem->setHtml(UBTextTools::cleanHtml(pString));

    textItem->initFontProperties();

    addItem(textItem);
    textItem->show();

    if (mUndoRedoStackEnabled) { //should be deleted after scene own undo stack implemented
        UBGraphicsItemUndoCommand* uc = new UBGraphicsItemUndoCommand(shared_from_this(), 0, textItem);
        UBApplication::undoStack->push(uc);
    }

    connect(textItem, SIGNAL(textUndoCommandAdded(UBGraphicsTextItem*)), this, SLOT(textUndoCommandAdded(UBGraphicsTextItem*)));

    textItem->setFocus();

    setDocumentUpdated();
    textItem->setPos(pTopLeft);

    return textItem;
}

void UBGraphicsScene::addItem(QGraphicsItem* item)
{
    UBCoreGraphicsScene::addItem(item);

    // the default z value is already set. This is the case when a svg file is read
    if(item->zValue() == DEFAULT_Z_VALUE
            || item->zValue() == UBZLayerController::errorNum())
    {
        qreal zvalue = mZLayerController->generateZLevel(item);
        UBGraphicsItem::assignZValue(item, zvalue);
    }

    else
        notifyZChanged(item, item->zValue());

    // The selection frame is created lazily on stack changes, even on undo
    // of the last stroke. It is a helper, not a new piece of page content.
    if (item != mSelectionFrame && !mTools.contains(item))
    {
        ++mItemCount;
        setModified(true);
    }

    auto widget = dynamic_cast<UBGraphicsWidgetItem*>(item);

    if (widget)
    {
        widget->initAPI();
    }

    UBGraphicsItem* ubitem = dynamic_cast<UBGraphicsItem*>(item);

    if (ubitem)
    {
        ubitem->Delegate()->sceneChanged(this);
    }
}

void UBGraphicsScene::addItems(const QSet<QGraphicsItem*>& items)
{
    foreach(QGraphicsItem* item, items) {
        UBCoreGraphicsScene::addItem(item);
        UBGraphicsItem::assignZValue(item, mZLayerController->generateZLevel(item));
    }

    mItemCount += items.size();
    setModified(true);
}

void UBGraphicsScene::removeItem(QGraphicsItem* item)
{
    item->setSelected(false);
    UBCoreGraphicsScene::removeItem(item);
    UBApplication::boardController->freezeW3CWidget(item, true);

    if (item != mSelectionFrame && !mTools.contains(item))
    {
        --mItemCount;
        setModified(true);
    }
}

void UBGraphicsScene::removeItems(const QSet<QGraphicsItem*>& items)
{
    foreach(QGraphicsItem* item, items)
        UBCoreGraphicsScene::removeItem(item);

    mItemCount -= items.size();
    setModified(true);
}

void UBGraphicsScene::deselectAllItems()
{
    foreach(QGraphicsItem *gi, selectedItems())
    {
        gi->clearFocus();
        gi->setSelected(false);
        // Hide selection frame
        if (mSelectionFrame) {
            mSelectionFrame->setEnclosedItems(QList<QGraphicsItem*>());
        }
        UBGraphicsTextItem* textItem = dynamic_cast<UBGraphicsTextItem*>(gi);
        if(textItem)
            textItem->activateTextEditor(false);
    }
}

void UBGraphicsScene::deselectAllItemsExcept(QGraphicsItem* item)
{
    foreach(QGraphicsItem* eachItem,selectedItems()){
        if(eachItem != item){
            eachItem->setSelected(false);

            UBGraphicsTextItem* textItem = dynamic_cast<UBGraphicsTextItem*>(eachItem);
            if(textItem)
                textItem->activateTextEditor(false);
        }
    }
}

/**
 * Return the bounding rectangle of all items on the page except for tools (ruler, compass,...)
 */
QRectF UBGraphicsScene::annotationsBoundingRect() const
{
    QRectF boundingRect;

    foreach (QGraphicsItem *item, items()) {
        auto* root = rootItem(item);
        if (!item->isVisible() || mTools.contains(root)
                || root->data(UBGraphicsItemData::ItemLayerType).toInt() >= UBItemLayerType::Tool
                || item->data(UBGraphicsItemData::ItemLayerType).toInt() >= UBItemLayerType::Tool)
            continue;
        const auto bounds = item->sceneBoundingRect();
        if (bounds.isValid() && qIsFinite(bounds.width()) && qIsFinite(bounds.height()))
            boundingRect |= bounds;
    }

    return boundingRect;
}

bool UBGraphicsScene::isEmpty() const
{
    return mItemCount == 0;
}

QGraphicsItem* UBGraphicsScene::setAsBackgroundObject(QGraphicsItem* item, bool pAdaptTransformation, bool pExpand)
{
    if (mBackgroundObject)
    {
        removeItem(mBackgroundObject);
        mBackgroundObject = 0;
    }

    if (item)
    {
        item->setFlag(QGraphicsItem::ItemIsSelectable, false);
        item->setFlag(QGraphicsItem::ItemIsMovable, false);
        item->setAcceptedMouseButtons(Qt::NoButton);
        item->setData(UBGraphicsItemData::ItemLayerType, UBItemLayerType::FixedBackground);

        if (pAdaptTransformation)
        {
            item = scaleToFitDocumentSize(item, true, 0, pExpand);
        }

        if (item->scene() != this)
            addItem(item);

        mZLayerController->setLayerType(item, itemLayerType::BackgroundItem);
        UBGraphicsItem::assignZValue(item, mZLayerController->generateZLevel(item));

        mBackgroundObject = item;

    }

    return item;
}

void UBGraphicsScene::unsetBackgroundObject()
{
    if (!mBackgroundObject)
        return;

    mBackgroundObject->setFlag(QGraphicsItem::ItemIsSelectable, true);
    mBackgroundObject->setFlag(QGraphicsItem::ItemIsMovable, true);
    mBackgroundObject->setAcceptedMouseButtons(Qt::LeftButton);

    // Item zLayer and Layer Type should be set by the caller of this function, as
    // it may depend on the object type, where it was before, etc.

    mBackgroundObject = 0;
}

QRectF UBGraphicsScene::normalizedSceneRect(qreal ratio)
{

    QRectF normalizedRect(nominalSize().width() / -2., nominalSize().height() / -2.,
        nominalSize().width(), nominalSize().height());

    foreach(QGraphicsItem* gi, items())
    {
        if(gi && gi->isVisible() && !mTools.contains(gi)
                && gi->data(UBGraphicsItemData::ItemLayerType).toInt() != UBItemLayerType::Control
                && rootItem(gi)->data(UBGraphicsItemData::ItemLayerType).toInt() != UBItemLayerType::Control)
        {
            normalizedRect = normalizedRect.united(gi->sceneBoundingRect());
        }
    }

    if (ratio > 0.0)
    {
        qreal normalizedRectRatio = normalizedRect.width() / normalizedRect.height();

        if (normalizedRectRatio > ratio)
        {
            //the normalized rect is too wide, we increase height
            qreal newHeight = normalizedRect.width() / ratio;
            qreal offset = (newHeight - normalizedRect.height()) / 2;
            normalizedRect.setY(normalizedRect.y() - offset);
            normalizedRect.setHeight(newHeight);
        }
        else if (normalizedRectRatio < ratio)
        {
            //the normalized rect is too high, we increase the width
            qreal newWidth = normalizedRect.height() * ratio;
            qreal offset = (newWidth - normalizedRect.width()) / 2;
            normalizedRect.setX(normalizedRect.x() - offset);
            normalizedRect.setWidth(newWidth);
        }
    }

    return normalizedRect;
}

QGraphicsItem *UBGraphicsScene::itemForUuid(QUuid uuid)
{
    QGraphicsItem *result = 0;

    //simple search before implementing container for fast access
    foreach (QGraphicsItem *item, items())
    {
        if (UBGraphicsScene::getPersonalUuid(item) == uuid && !uuid.isNull()) {
            result = item;
        }
    }

    return result;
}

void UBGraphicsScene::setDocument(std::shared_ptr<UBDocumentProxy> pDocument)
{
    if (pDocument != mDocument)
    {
        if (mDocument)
        {
            setModified(true);
        }

        mDocument = pDocument;
    }
}

QGraphicsItem* UBGraphicsScene::scaleToFitDocumentSize(QGraphicsItem* item, bool center, int margin, bool expand)
{
    int maxWidth = mNominalSize.width() - (margin * 2);
    int maxHeight = mNominalSize.height() - (margin * 2);

    QRectF size = item->sceneBoundingRect();

    if (expand || size.width() > maxWidth || size.height() > maxHeight)
    {
        qreal ratio = qMin(maxWidth / size.width(), maxHeight / size.height());

        item->setTransform(QTransform::fromScale(ratio, ratio), true);

        if(center)
        {
            item->setPos(item->sceneBoundingRect().width() / -2.0,
                item->sceneBoundingRect().height() / -2.0);
        }
    }

    return item;
}

void UBGraphicsScene::addRuler(QPointF center)
{
    UBGraphicsRuler* ruler = new UBGraphicsRuler(); // mem : owned and destroyed by the scene
    mTools << ruler;
    QRectF rect = ruler->rect();
    ruler->setRect(center.x() - rect.width()/2, center.y() - rect.height()/2, rect.width(), rect.height());

    ruler->setData(UBGraphicsItemData::ItemLayerType, QVariant(UBItemLayerType::Tool));

    addItem(ruler);

    ruler->setVisible(true);
    setModified(true);
}

void UBGraphicsScene::addAxes(QPointF center)
{
    UBGraphicsAxes* axes = new UBGraphicsAxes(); // mem : owned and destroyed by the scene

    axes->setData(UBGraphicsItemData::ItemLayerType, QVariant(UBItemLayerType::Tool));

    addItem(axes);

    QPointF itemSceneCenter = axes->sceneBoundingRect().center();
    axes->moveBy(center.x() - itemSceneCenter.x(), center.y() - itemSceneCenter.y());

    axes->setVisible(true);
}

void UBGraphicsScene::addProtractor(QPointF center)
{
    // Protractor

    UBGraphicsProtractor* protractor = new UBGraphicsProtractor(); // mem : owned and destroyed by the scene
    mTools << protractor;

    protractor->setData(UBGraphicsItemData::ItemLayerType, QVariant(UBItemLayerType::Tool));

    addItem(protractor);

    QPointF itemSceneCenter = protractor->sceneBoundingRect().center();
    protractor->moveBy(center.x() - itemSceneCenter.x(), center.y() - itemSceneCenter.y());

    protractor->setVisible(true);
    setModified(true);
}

void UBGraphicsScene::addTriangle(QPointF center)
{
    // Triangle

    UBGraphicsTriangle* triangle = new UBGraphicsTriangle(); // mem : owned and destroyed by the scene
    mTools << triangle;

    triangle->setData(UBGraphicsItemData::ItemLayerType, QVariant(UBItemLayerType::Tool));

    addItem(triangle);

    QPointF itemSceneCenter = triangle->sceneBoundingRect().center();
    triangle->moveBy(center.x() - itemSceneCenter.x(), center.y() - itemSceneCenter.y());

    triangle->setVisible(true);
    setModified(true);
}

void UBGraphicsScene::addMagnifier(UBMagnifierParams params)
{
    // can have only one magnifier at one time
    if(magniferControlViewWidget) return;

    QWidget *cContainer = (QWidget*)(UBApplication::boardController->controlContainer());
    QGraphicsView *cView = (QGraphicsView*)UBApplication::boardController->controlView();
    QGraphicsView *dView = (QGraphicsView*)UBApplication::boardController->displayView();

    QPoint dvZeroPoint = dView->mapToGlobal(QPoint(0,0));

    int cvW = cView->width();
    int dvW = dView->width();
    qreal wCoeff = (qreal)dvW / (qreal)cvW;

    int cvH = cView->height();
    int dvH = dView->height();
    qreal hCoeff = (qreal)dvH / (qreal)cvH;

    QPoint ccPoint(params.x,params.y);
    QPoint globalPoint = cContainer->mapToGlobal(ccPoint);
    QPoint cvPoint = cView->mapFromGlobal(globalPoint);
    QPoint dvPoint( cvPoint.x() * wCoeff + dvZeroPoint.x(), cvPoint.y() * hCoeff + dvZeroPoint.y());

    magniferControlViewWidget = new UBMagnifier((QWidget*)(UBApplication::boardController->controlContainer()), true);
    magniferControlViewWidget->setGrabView((QGraphicsView*)UBApplication::boardController->controlView());
    magniferControlViewWidget->setMoveView((QWidget*)(UBApplication::boardController->controlContainer()));
    magniferControlViewWidget->setSize(params.sizePercentFromScene);
    magniferControlViewWidget->setZoom(params.zoom);

    magniferDisplayViewWidget = new UBMagnifier((QWidget*)(UBApplication::boardController->displayView()), false);
    magniferDisplayViewWidget->setGrabView((QGraphicsView*)UBApplication::boardController->controlView());
    magniferDisplayViewWidget->setMoveView((QGraphicsView*)UBApplication::boardController->displayView());
    magniferDisplayViewWidget->setSize(params.sizePercentFromScene);
    magniferDisplayViewWidget->setZoom(params.zoom);

    magniferControlViewWidget->grabNMove(globalPoint, globalPoint, true);
    magniferDisplayViewWidget->grabNMove(globalPoint, dvPoint, true);
    magniferControlViewWidget->show();
    magniferDisplayViewWidget->show();

    connect(magniferControlViewWidget, SIGNAL(magnifierMoved_Signal(QPoint)), this, SLOT(moveMagnifier(QPoint)));
    connect(magniferControlViewWidget, SIGNAL(magnifierClose_Signal()), this, SLOT(closeMagnifier()));
    connect(magniferControlViewWidget, SIGNAL(magnifierZoomIn_Signal()), this, SLOT(zoomInMagnifier()));
    connect(magniferControlViewWidget, SIGNAL(magnifierZoomOut_Signal()), this, SLOT(zoomOutMagnifier()));
    connect(magniferControlViewWidget, SIGNAL(magnifierDrawingModeChange_Signal(int)), this, SLOT(changeMagnifierMode(int)));
    connect(magniferControlViewWidget, SIGNAL(magnifierResized_Signal(qreal)), this, SLOT(resizedMagnifier(qreal)));

    setModified(true);
}

void UBGraphicsScene::moveMagnifier()
{
   if (magniferControlViewWidget)
   {
       QPoint magnifierPos = QPoint(magniferControlViewWidget->pos().x() + magniferControlViewWidget->size().width() / 2, magniferControlViewWidget->pos().y() + magniferControlViewWidget->size().height() / 2 );
       moveMagnifier(magnifierPos, true);
       setModified(true);
   }
}

void UBGraphicsScene::moveMagnifier(QPoint newPos, bool forceGrab)
{
    QWidget *cContainer = (QWidget*)(UBApplication::boardController->controlContainer());
    QGraphicsView *cView = (QGraphicsView*)UBApplication::boardController->controlView();
    QGraphicsView *dView = (QGraphicsView*)UBApplication::boardController->displayView();

    QPoint dvZeroPoint = dView->mapToGlobal(QPoint(0,0));

    int cvW = cView->width();
    int dvW = dView->width();
    qreal wCoeff = (qreal)dvW / (qreal)cvW;

    int cvH = cView->height();
    int dvH = dView->height();
    qreal hCoeff = (qreal)dvH / (qreal)cvH;

    QPoint globalPoint = cContainer->mapToGlobal(newPos);
    QPoint cvPoint = cView->mapFromGlobal(globalPoint);
    QPoint dvPoint( cvPoint.x() * wCoeff + dvZeroPoint.x(), cvPoint.y() * hCoeff + dvZeroPoint.y());

    magniferControlViewWidget->grabNMove(globalPoint, globalPoint, forceGrab, false);
    magniferDisplayViewWidget->grabNMove(globalPoint, dvPoint, forceGrab, true);

    setModified(true);
}

void UBGraphicsScene::closeMagnifier()
{
    DisposeMagnifierQWidgets();
    setModified(true);
}

void UBGraphicsScene::zoomInMagnifier()
{
    if(magniferControlViewWidget->params.zoom < 8)
    {
        magniferControlViewWidget->setZoom(magniferControlViewWidget->params.zoom + 0.5);
        magniferDisplayViewWidget->setZoom(magniferDisplayViewWidget->params.zoom + 0.5);
    }
}

void UBGraphicsScene::zoomOutMagnifier()
{
    if(magniferControlViewWidget->params.zoom > 1)
    {
        magniferControlViewWidget->setZoom(magniferControlViewWidget->params.zoom - 0.5);
        magniferDisplayViewWidget->setZoom(magniferDisplayViewWidget->params.zoom - 0.5);
        setModified(true);
    }
}

void UBGraphicsScene::changeMagnifierMode(int mode)
{
    if(magniferControlViewWidget)
        magniferControlViewWidget->setDrawingMode(mode);

    if(magniferDisplayViewWidget)
        magniferDisplayViewWidget->setDrawingMode(mode);
}

void UBGraphicsScene::resizedMagnifier(qreal newPercent)
{
    if(newPercent > 18 && newPercent < 50)
    {
        magniferControlViewWidget->setSize(newPercent);
        magniferControlViewWidget->grabPoint();
        magniferDisplayViewWidget->setSize(newPercent);
        magniferDisplayViewWidget->grabPoint();
        setModified(true);
    }
}

void UBGraphicsScene::stylusToolChanged(int tool, int previousTool)
{
    if (tool != previousTool)
    {
        hideTool();

        if (polygonDrawingActive() && tool != UBStylusTool::Line)
            cancelPolygonDrawing();

        if (mInputDeviceIsPressed)
        {
            // tool was changed while input device is pressed
            // simulate release and press to terminate previous strokes
            inputDeviceRelease(previousTool);
            if (tool != UBStylusTool::Pointer) inputDevicePress(mCurrentPoint);
        }
        else if (previousTool >= 0 && tool != UBStylusTool::Pointer)
        {
            inputDeviceMove(mCurrentPoint);
        }
    }
}

void UBGraphicsScene::controlViewportChanged()
{
    // inform all UBGraphicsWidgetItems about viewport change
    // partial workaround for QTBUG-109068
    foreach (QGraphicsItem *item, items())
    {
        if (item->type() == UBGraphicsWidgetItem::Type)
        {
            UBGraphicsWidgetItem* widgetItem = qgraphicsitem_cast<UBGraphicsWidgetItem *>(item);
            widgetItem->updatePosition();
        }
    }
}

void UBGraphicsScene::addCompass(QPointF center)
{
    UBGraphicsCompass* compass = new UBGraphicsCompass(); // mem : owned and destroyed by the scene
    mTools << compass;
    addItem(compass);

    QRectF rect = compass->rect();
    compass->setRect(center.x() - rect.width() / 2, center.y() - rect.height() / 2, rect.width(), rect.height());

    compass->setData(UBGraphicsItemData::ItemLayerType, QVariant(UBItemLayerType::Tool));

    compass->setVisible(true);
    setModified(true);
}

void UBGraphicsScene::addCache()
{
    UBGraphicsCache* cache = graphicsCache();

    if (!items().contains(cache)) {
        addItem(cache);

        cache->setData(UBGraphicsItemData::ItemLayerType, QVariant(UBItemLayerType::Tool));

        cache->setVisible(true);
        cache->setSelected(true);
        setModified(true);
        UBApplication::boardController->notifyCache(true);
        UBApplication::boardController->notifyPageChanged();
    }
}

UBGraphicsCache* UBGraphicsScene::graphicsCache()
{
    if (!mGraphicsCache)
    {
        mGraphicsCache = new UBGraphicsCache;
        // The spotlight is reused even after being removed from the board.
        // The scene's deletion set owns it exactly once, including during
        // deserialization before addItem() and while temporarily detached.
        addItemToDeletion(mGraphicsCache);
    }

    return mGraphicsCache;
}

bool UBGraphicsScene::isSnapping() const
{
    return UBApplication::mainWindow->actionSnap->isChecked();
}

QPointF UBGraphicsScene::snap(const QPointF& point, double* force, std::optional<QPointF> proposedPoint, QPointF* gridSnapPoint) const
{
    QPointF snapPoint{point};
    double snapForce{0};
    double gridSize = backgroundGridSize();

    if (mIntermediateLines)
    {
        gridSize /= 2.;
    }

    // y axis
    double floorY = std::floor(point.y () / gridSize) * gridSize;
    snapPoint.setY(point.y() - floorY < gridSize / 2. ? floorY : floorY + gridSize);

    // for blank background, use same snapping as for grid
    if (mPageBackground == UBPageBackground::crossed || mPageBackground == UBPageBackground::plain)
    {
        // x axis
        double floorX = std::floor(point.x () / gridSize) * gridSize;
        snapPoint.setX(point.x() - floorX < gridSize / 2. ? floorX : floorX + gridSize);
    }

    // force is a number between 0 and 1 based on the manhattan distance of the snap point
    // from the original point
    double relativeDist = (snapPoint - point).manhattanLength() / gridSize;
    snapForce = std::max(1. - relativeDist, 0.);

    if (gridSnapPoint)
    {
        *gridSnapPoint = snapPoint;
    }

    if (proposedPoint)
    {
        // compute force for proposed point and take that if it has higher force
        double relativeDist = (proposedPoint.value() - point).manhattanLength() / gridSize;
        double proposedForce = std::max(1. - relativeDist, 0.);

        if (proposedForce > snapForce)
        {
            snapForce = proposedForce;
            snapPoint = proposedPoint.value();
        }
    }

    if (force)
    {
        *force = snapForce;
    }

    return snapPoint - point;
}

QPointF UBGraphicsScene::snap(const std::vector<QPointF>& corners, int* snapIndex) const
{
    if (corners.empty())
    {
        if (snapIndex)
        {
            *snapIndex = -1;
        }

        return QPointF{};
    }

    std::vector<double> forces;
    std::vector<QPointF> snapVectors;

    for (const auto& corner : corners)
    {
        double force = 0.;
        snapVectors.emplace_back(snap(corner, &force));
        forces.emplace_back(force);
    }

    const auto maxElement = std::max_element(forces.cbegin(), forces.cend());
    const auto index = std::distance(forces.cbegin(), maxElement);

    if (snapIndex)
    {
        *snapIndex = index;
    }

    return snapVectors[index];
}

QPointF UBGraphicsScene::snap(const QRectF& rect, Qt::Corner* corner) const
{
    int snapIndex;
    std::vector<QPointF> rectPoints{rect.topLeft(), rect.topRight(), rect.bottomLeft(), rect.bottomRight()};
    const auto offset = snap(rectPoints, &snapIndex);
    const auto snapCorner = Qt::Corner(snapIndex);

    if (corner)
    {
        *corner = snapCorner;
    }

    if (!offset.isNull())
    {
        auto* view = UBApplication::boardController->controlView();
        view->updateSnapIndicator(snapCorner, rectPoints.at(snapIndex) + offset);
    }

    return offset;
}

QRectF UBGraphicsScene::itemRect(const QGraphicsItem* item)
{
    // compute an item's rectangle in item coordinates
    // taking into account the shape of the item and
    // the nature of nominal lines
    QRectF bounds = item->boundingRect();

    const QAbstractGraphicsShapeItem* shapeItem = dynamic_cast<const QAbstractGraphicsShapeItem*>(item);

    if (shapeItem && shapeItem->pen().style() != Qt::NoPen)
    {
        qreal margin = shapeItem->pen().widthF() / 2.f;
        bounds -= QMarginsF(margin, margin, margin, margin);
    }

    // Try to find out whether the item is a single line
    // Note: this only works for lines drawn within the current session as the isNominalLine
    // and originalLine attributes are lost when serializing the document.
    const UBGraphicsStrokesGroup* strokesGroup = dynamic_cast<const UBGraphicsStrokesGroup*>(item);

    if (strokesGroup && strokesGroup->childItems().count() == 1)
    {
        UBGraphicsPolygonItem* polygonItem = dynamic_cast<UBGraphicsPolygonItem*>(strokesGroup->childItems().at(0));

        if (polygonItem && polygonItem->isNominalLine())
        {
            const auto line = polygonItem->originalLine();
            bounds = QRectF{line.p1(), line.p2()};
        }
    }

    return bounds;
}

void UBGraphicsScene::addMask(const QPointF &center)
{
    UBGraphicsCurtainItem* curtain = new UBGraphicsCurtainItem(); // mem : owned and destroyed by the scene
    mTools << curtain;

    addItem(curtain);

    QRectF rect = UBApplication::boardController->activeScene()->normalizedSceneRect();
    rect.setRect(center.x() - rect.width()/4, center.y() - rect.height()/4, rect.width()/2 , rect.height()/2);
    curtain->setRect(rect);
    curtain->setVisible(true);
    curtain->setSelected(true);
}

void UBGraphicsScene::setRenderingQuality(UBItem::RenderingQuality pRenderingQuality, UBItem::CacheBehavior cacheBehavior)
{
    foreach (auto item, items())
    {
        UBItem *ubItem = dynamic_cast<UBItem*>(item);

        if (ubItem)
        {
            ubItem->setRenderingQuality(pRenderingQuality);
            ubItem->setCacheBehavior(cacheBehavior);
        }
    }
}

QList<QUrl> UBGraphicsScene::relativeDependenciesOfItem(QGraphicsItem* item) const
{
    QList<QUrl> relativePaths;

    UBGraphicsVideoItem *videoItem = dynamic_cast<UBGraphicsVideoItem*> (item);
    if (videoItem){
        QString completeFileName = QFileInfo(videoItem->mediaFileUrl().toLocalFile()).fileName();
        QString path = UBPersistenceManager::videoDirectory + "/";
        relativePaths << QUrl(path + completeFileName);
        return relativePaths;
    }

    UBGraphicsAudioItem *audioItem =  dynamic_cast<UBGraphicsAudioItem*> (item);
    if (audioItem){
        QString completeFileName = QFileInfo(audioItem->mediaFileUrl().toLocalFile()).fileName();
        QString path = UBPersistenceManager::audioDirectory + "/";
        relativePaths << QUrl(path + completeFileName);
        return relativePaths;
    }

    UBGraphicsWidgetItem* widget = dynamic_cast<UBGraphicsWidgetItem*>(item);
    if(widget){
        QString widgetPath = UBPersistenceManager::widgetDirectory + "/" + widget->uuid().toString() + ".wgt";
        QString screenshotPath = UBPersistenceManager::widgetDirectory + "/" + widget->uuid().toString().remove("{").remove("}") + ".png";
        relativePaths << QUrl(widgetPath);
        relativePaths << QUrl(screenshotPath);
        return relativePaths;
    }

    UBGraphicsPixmapItem* pixmapItem = dynamic_cast<UBGraphicsPixmapItem*>(item);
    if(pixmapItem){
        QDir imageDir = mDocument->persistencePath() + "/" + UBPersistenceManager::imageDirectory;
        QStringList imageFiles = imageDir.entryList({pixmapItem->uuid().toString() + ".*"});

        if (!imageFiles.isEmpty())
        {
            relativePaths << QUrl(UBPersistenceManager::imageDirectory + "/" + imageFiles.last());
        }

        return relativePaths;
    }

    UBGraphicsSvgItem* svgItem = dynamic_cast<UBGraphicsSvgItem*>(item);
    if(svgItem){
        relativePaths << QUrl(UBPersistenceManager::imageDirectory + "/" + svgItem->uuid().toString() + ".svg");
        return relativePaths;
    }

    return relativePaths;
}

QList<QUrl> UBGraphicsScene::relativeDependencies() const
{
    QList<QUrl> relativePaths;

    foreach(auto item, items())
    {
        UBGraphicsGroupContainerItem* groupItem = dynamic_cast<UBGraphicsGroupContainerItem*>(item);
        if(groupItem)
        {
            foreach (QGraphicsItem* child, groupItem->childItems())
            {
                relativePaths << relativeDependenciesOfItem(child);
            }
        }
        else
            relativePaths << relativeDependenciesOfItem(item);
    }

    return relativePaths;
}

QSize UBGraphicsScene::nominalSize()
{
    if (mDocument && !mNominalSize.isValid())
    {
        mNominalSize = mDocument->defaultDocumentSize();
    }

    return mNominalSize;
}

/**
 * @brief Return the scene's boundary size, including any background item
 *
 * If no background item is present, this returns nominalSize()
 */
QSize UBGraphicsScene::sceneSize()
{
    UBGraphicsPDFItem *pdfItem = qgraphicsitem_cast<UBGraphicsPDFItem*>(backgroundObject());

    if (pdfItem) {
        QRectF targetRect = pdfItem->sceneBoundingRect();
        return targetRect.size().toSize();
    }

    else
        return nominalSize();
}

QSizeF UBGraphicsScene::sceneSizeF() const
{
    UBGraphicsPDFItem *pdfItem = qgraphicsitem_cast<UBGraphicsPDFItem*>(backgroundObject());

    if (pdfItem)
    {
        QRectF targetRect = pdfItem->sceneBoundingRect();
        return targetRect.size();
    }
    else if (mDocument && !mNominalSize.isValid())
    {
        return mDocument->defaultDocumentSize();
    }
    else
    {
        return mNominalSize;
    }
}

void UBGraphicsScene::setNominalSize(const QSize& pSize)
{
    if (nominalSize() != pSize)
    {
        mNominalSize = pSize;
        updateBackground();

        if(mDocument)
            mDocument->setDefaultDocumentSize(pSize);
    }
}

void UBGraphicsScene::setNominalSize(int pWidth, int pHeight)
{
     setNominalSize(QSize(pWidth, pHeight));
}

void UBGraphicsScene::setSelectedZLevel(QGraphicsItem * item)
{
    // Selecting an image (including a group containing one) must not change
    // its content stacking. Its independent selection controls float above.
    if (containsImage(item)) return;
    item->setZValue(mZLayerController->generateZLevel(itemLayerType::SelectedItem));
}

void UBGraphicsScene::setOwnZlevel(QGraphicsItem *item)
{
    item->setZValue(item->data(UBGraphicsItemData::ItemOwnZValue).toReal());
}

QUuid UBGraphicsScene::getPersonalUuid(QGraphicsItem *item)
{
    QString idCandidate = item->data(UBGraphicsItemData::ItemUuid).toString();
    return idCandidate == QUuid().toString() ? QUuid() : QUuid(idCandidate);
}

qreal UBGraphicsScene::changeZLevelTo(QGraphicsItem *item, UBZLayerController::moveDestination dest, bool addUndo)
{
    if (item->type() == UBGraphicsPixmapItem::Type || item->type() == UBGraphicsSvgItem::Type) {
        UBImageLayerPolicy::Placement placement = UBImageLayerPolicy::Up;
        switch (dest) {
        case UBZLayerController::down: placement = UBImageLayerPolicy::Down; break;
        case UBZLayerController::top: placement = UBImageLayerPolicy::Top; break;
        case UBZLayerController::bottom: placement = UBImageLayerPolicy::Bottom; break;
        default: break;
        }
        arrangeImage(item, placement, addUndo);
        return item->data(UBGraphicsItemData::ItemOwnZValue).toReal();
    }
    qreal previousZVal = item->data(UBGraphicsItemData::ItemOwnZValue).toReal();
    qreal res = mZLayerController->changeZLevelTo(item, dest);

    if(addUndo){
        UBGraphicsItemZLevelUndoCommand* uc = new UBGraphicsItemZLevelUndoCommand(shared_from_this(), item, previousZVal, dest);
        UBApplication::undoStack->push(uc);
    }

    return res;
}

void UBGraphicsScene::arrangeImage(QGraphicsItem* image, UBImageLayerPolicy::Placement placement, bool addUndo)
{
    if (!image || image->scene() != this || image->parentItem() || image == backgroundObject()) return;
    if (image->type() != UBGraphicsPixmapItem::Type && image->type() != UBGraphicsSvgItem::Type) return;
    QVector<UBImageLayerPolicy::Entry> before;
    for (auto* item : items(Qt::AscendingOrder)) {
        if (item->parentItem() || item == backgroundObject()) continue;
        if (item->data(UBGraphicsItemData::itemLayerType).toInt() != itemLayerType::ObjectItem) continue;
        if (item->data(UBGraphicsItemData::ItemLayerType).toInt() == UBItemLayerType::Control) continue;
        const QVariant ownZ = item->data(UBGraphicsItemData::ItemOwnZValue);
        before.append({item, ownZ.isValid() ? ownZ.toReal() : item->zValue(), containsInk(item)});
    }
    before = UBImageLayerPolicy::ordered(before);
    const auto after = UBImageLayerPolicy::plan(before, image, placement);
    if (after.isEmpty()) return;
    bool changed = false;
    for (int i = 0; i < before.size(); ++i)
        if (before[i].item != after[i].item) { changed = true; break; }
    if (!changed) return;
    if (addUndo && mUndoRedoStackEnabled && UBApplication::undoStack)
        UBApplication::undoStack->push(new ImageLayerUndoCommand(shared_from_this(), before, after));
    else
        applyImageLayers(this, after);
}

QGraphicsItem* UBGraphicsScene::rootItem(QGraphicsItem* item) const
{
    QGraphicsItem* root = item;

    while (root->parentItem())
    {
        root = root->parentItem();
    }

    return root;
}

void UBGraphicsScene::drawItems (QPainter * painter, int numItems,
        QGraphicsItem * items[], const QStyleOptionGraphicsItem options[], QWidget * widget)
{
    if (mRenderingContext == NonScreen || mRenderingContext == PdfExport || mRenderingContext == Overview)
    {
        int count = 0;

        QGraphicsItem** itemsFiltered = new QGraphicsItem*[numItems];
        QStyleOptionGraphicsItem *optionsFiltered = new QStyleOptionGraphicsItem[numItems];

        for (int i = 0; i < numItems; i++)
        {
            QGraphicsItem* root = rootItem(items[i]);
            const bool editorControl = items[i]->data(UBGraphicsItemData::ItemLayerType).toInt() == UBItemLayerType::Control
                    || root->data(UBGraphicsItemData::ItemLayerType).toInt() == UBItemLayerType::Control;
            // Modern selection frames/proxy toolbars are independent Control
            // items, not registered measurement tools. Keep all editor controls
            // out of thumbnails/PDF, just as the Podcast path already does.
            if (!mTools.contains(root) && !editorControl && !isPolygonPreviewItem(items[i]))
            {
                bool isPdfItem =  qgraphicsitem_cast<UBGraphicsPDFItem*> (items[i]) != NULL;
                if(!isPdfItem || mRenderingContext != PdfExport)
                {
                    itemsFiltered[count] = items[i];
                    optionsFiltered[count] = options[i];
                    count++;
                }
            }
        }

        QGraphicsScene::drawItems(painter, count, itemsFiltered, optionsFiltered, widget);

        delete[] optionsFiltered;
        delete[] itemsFiltered;

    }
    else if (mRenderingContext == Podcast)
    {
        int count = 0;

        QGraphicsItem** itemsFiltered = new QGraphicsItem*[numItems];
        QStyleOptionGraphicsItem *optionsFiltered = new QStyleOptionGraphicsItem[numItems];

        for (int i = 0; i < numItems; i++)
        {
            bool ok;
            int itemLayerType = items[i]->data(UBGraphicsItemData::ItemLayerType).toInt(&ok);
            if (ok && (itemLayerType >= UBItemLayerType::FixedBackground && itemLayerType <= UBItemLayerType::Tool))
            {
                itemsFiltered[count] = items[i];
                optionsFiltered[count] = options[i];
                count++;
            }
        }

        QGraphicsScene::drawItems(painter, count, itemsFiltered, optionsFiltered, widget);

        delete[] optionsFiltered;
        delete[] itemsFiltered;

    }
    else
    {
        QGraphicsScene::drawItems(painter, numItems, items, options, widget);
    }
}

void UBGraphicsScene::drawBackground(QPainter *painter, const QRectF &rect)
{
    // The overview supplies its own background. Iterating the page grid over
    // distant notes would do unbounded work for subpixel lines.
    if (mRenderingContext == Overview)
        return;

    if (mIsDesktopMode)
    {
        QGraphicsScene::drawBackground (painter, rect);
        return;
    }

    bool darkBackground = isDarkBackground ();

    if (darkBackground)
    {
        painter->fillRect (rect, QBrush (QColor (Qt::black)));
    }
    else
    {
        painter->fillRect (rect, QBrush (QColor (Qt::white)));
    }

    if (mZoomFactor > 0.5)
    {
        QColor bgCrossColor;

        if (darkBackground)
            bgCrossColor = QColor(UBSettings::settings()->boardCrossColorDarkBackground->get().toString());
        else
            bgCrossColor = QColor(UBSettings::settings()->boardCrossColorLightBackground->get().toString());
        if (mZoomFactor < 0.7)
        {
            int alpha = 255 * mZoomFactor / 2;
            bgCrossColor.setAlpha (alpha); // fade the crossing on small zooms
        }

        qreal gridSize = backgroundGridSize();
        painter->setPen (bgCrossColor);

        if (mPageBackground == UBPageBackground::crossed)
        {
            qreal firstY = ((int) (rect.y () / gridSize)) * gridSize;

            for (qreal yPos = firstY; yPos < rect.y () + rect.height (); yPos += gridSize)
            {
                painter->drawLine (rect.x (), yPos, rect.x () + rect.width (), yPos);
            }

            qreal firstX = ((int) (rect.x () / gridSize)) * gridSize;

            for (qreal xPos = firstX; xPos < rect.x () + rect.width (); xPos += gridSize)
            {
                painter->drawLine (xPos, rect.y (), xPos, rect.y () + rect.height ());
            }

            if (mIntermediateLines)
            {
                QColor intermediateColor = bgCrossColor;
                intermediateColor.setAlphaF(0.5 * bgCrossColor.alphaF());
                painter->setPen(intermediateColor);

                for (qreal yPos = firstY - gridSize/2; yPos < rect.y () + rect.height (); yPos += gridSize)
                {
                    painter->drawLine (rect.x (), yPos, rect.x () + rect.width (), yPos);
                }

                for (qreal xPos = firstX - gridSize/2; xPos < rect.x () + rect.width (); xPos += gridSize)
                {
                    painter->drawLine (xPos, rect.y (), xPos, rect.y () + rect.height ());
                }
            }
        }

        else if (mPageBackground == UBPageBackground::ruled)
        {
            if(UBSettings::settings()->isSeyesRuledBackground())
            {
                qreal gridSizeSeyes = gridSize * 2; // The grid size must be bigger
                int nbMarginCase = 1; // a small left margin of one gridSize

                QPen seyesSquare ("#8e7cc3");
                seyesSquare.setWidthF (2.);

                QColor interlineColor("#6fa8dc");
                interlineColor.setAlphaF(0.6);
                QPen interlinePen(interlineColor);
                interlinePen.setWidthF(2.);

                QPen redLineMargin(QColor("red"));
                redLineMargin.setWidthF(2.);

                // Horizontal lines

                qreal firstY = ((int) (rect.y () / gridSizeSeyes)) * gridSizeSeyes;

                for (qreal yPos = firstY; yPos < rect.y () + rect.height (); yPos += gridSizeSeyes)
                {
                    painter->setPen (seyesSquare);
                    painter->drawLine (rect.x (), yPos, rect.x () + rect.width (), yPos);
                    painter->setPen (interlinePen);
                    painter->drawLine (rect.x (), yPos+gridSizeSeyes/4, rect.x () + rect.width (), yPos+gridSizeSeyes/4);
                    painter->drawLine (rect.x (), yPos+2*gridSizeSeyes/4, rect.x () + rect.width (), yPos+2*gridSizeSeyes/4);
                    painter->drawLine (rect.x (), yPos+3*gridSizeSeyes/4, rect.x () + rect.width (), yPos+3*gridSizeSeyes/4);
                }

                // Vertical margin

                qreal firstX = ((int) nbMarginCase * gridSizeSeyes) - mNominalSize.width() / 2.;

                painter->setPen(redLineMargin);
                painter->drawLine (firstX, rect.y (), firstX, rect.y () + rect.height ());

                // Vertical lines

                firstX = ((int) (nbMarginCase + 1) * gridSizeSeyes) - mNominalSize.width() / 2.;

                painter->setPen (seyesSquare);
                for (qreal xPos = firstX; xPos < rect.x () + rect.width (); xPos += gridSizeSeyes)
                {
                    painter->drawLine (xPos, rect.y (), xPos, rect.y () + rect.height ());
                }
            }
            else
            {
                qreal firstY = ((int) (rect.y () / backgroundGridSize())) * backgroundGridSize();

                for (qreal yPos = firstY; yPos < rect.y () + rect.height (); yPos += backgroundGridSize())
                {
                    painter->drawLine (rect.x (), yPos, rect.x () + rect.width (), yPos);
                }

                if (mIntermediateLines) {
                    QColor intermediateColor = bgCrossColor;
                    intermediateColor.setAlphaF(0.5 * bgCrossColor.alphaF());
                    painter->setPen(intermediateColor);

                    for (qreal yPos = firstY - gridSize/2; yPos < rect.y () + rect.height (); yPos += gridSize)
                    {
                        painter->drawLine (rect.x (), yPos, rect.x () + rect.width (), yPos);
                    }
                }
            }
        }
    }
}

void UBGraphicsScene::keyReleaseEvent(QKeyEvent * keyEvent)
{
    // let's propagate the event through the scene's children to
    // see if it must be handled by a child before trying to handle it as
    // a scene key event. Note that the child must accept() the event
    // to stop the propagation.
    keyEvent->ignore();
    QGraphicsScene::keyReleaseEvent(keyEvent);

    if (!keyEvent->isAccepted())
    {
        // Select All scene event
        if(keyEvent->matches(QKeySequence::SelectAll))
        {
            foreach(auto item, items())
            {
                UBGraphicsItem* ubGraphicsItem = dynamic_cast<UBGraphicsItem*>(item);

                if (ubGraphicsItem) //only select items that inherit from UBGraphicsItem
                    item->setSelected(true);
            }

            keyEvent->accept();
        }

        // Delete selection scene event
#ifdef Q_OS_MAC
        if (keyEvent->key() == Qt::Key_Backspace)
#else
        if (keyEvent->matches(QKeySequence::Delete))
#endif
        {
            foreach(QGraphicsItem* item, selectedItems())
            {
                UBGraphicsItem* ubGraphicsItem = dynamic_cast<UBGraphicsItem*>(item);
                if (ubGraphicsItem)
                {
                    ubGraphicsItem->remove();
                }
                else //should never happen ?
                {
                    UBCoreGraphicsScene::removeItem(item);
                }
            }

            keyEvent->accept();
        }

        updateSelectionFrame();
    }
}

bool UBGraphicsScene::hasTextItemWithFocus(UBGraphicsGroupContainerItem *item){
    bool bHasFocus = false;

    foreach(QGraphicsItem* pItem, item->childItems()){
        UBGraphicsTextItem *text_item = dynamic_cast<UBGraphicsTextItem*>(pItem);
        if (NULL != text_item){
            if(text_item->hasFocus()){
                bHasFocus = true;
                break;
            }
        }
    }

    return bHasFocus;
}


void UBGraphicsScene::simplifyCurrentStroke()
{
    if (!mCurrentStroke)
        return;

    UBGraphicsStroke* simplerStroke = mCurrentStroke->simplify();
    if (!simplerStroke)
        return;

    foreach(UBGraphicsPolygonItem* poly, mCurrentStroke->polygons()){
        mPreviousPolygonItems.removeAll(poly);
        removeItem(poly);
    }

    mCurrentStroke = simplerStroke;

    foreach(UBGraphicsPolygonItem* poly, mCurrentStroke->polygons()) {
        addItem(poly);
        mPreviousPolygonItems.append(poly);
    }

}

void UBGraphicsScene::setDocumentUpdated()
{
    if (document())
    {
        QDateTime now = QDateTime::currentDateTime();
        document()->setMetaData(UBSettings::documentUpdatedAt, UBStringUtils::toUtcIsoDateTime(now));
    }
}

void UBGraphicsScene::updateBackground()
{
    foreach(QGraphicsView* view, views())
    {
        view->resetCachedContent();
    }

}

void UBGraphicsScene::createEraiser()
{
    if (UBSettings::settings()->showEraserPreviewCircle->get().toBool()) {
        mEraser = new QGraphicsEllipseItem(); // mem : owned and destroyed by the scene
        mEraser->setRect(QRect(0, 0, 0, 0));
        mEraser->setVisible(false);

        updateEraserColor();

        mEraser->setData(UBGraphicsItemData::ItemLayerType, QVariant(UBItemLayerType::Control));
        mEraser->setData(UBGraphicsItemData::itemLayerType, QVariant(itemLayerType::Eraiser)); //Necessary to set if we want z value to be assigned correctly

        mTools << mEraser;
        UBGraphicsScene::addItem(mEraser);
    }
}

void UBGraphicsScene::createPointer()
{
    mPointer = new LaserPointerItem(); // owned and destroyed by the scene
    mPointer->setVisible(false);

    mPointer->setData(UBGraphicsItemData::ItemLayerType, QVariant(UBItemLayerType::Tool));
    mPointer->setData(UBGraphicsItemData::itemLayerType, QVariant(itemLayerType::Pointer)); //Necessary to set if we want z value to be assigned correctly

    mTools << mPointer;
    UBGraphicsScene::addItem(mPointer);
}

void UBGraphicsScene::createMarkerCircle()
{
    if (UBSettings::settings()->showMarkerPreviewCircle->get().toBool()) {
        mMarkerCircle = new QGraphicsEllipseItem();

        mMarkerCircle->setRect(QRect(0, 0, 0, 0));
        mMarkerCircle->setVisible(false);

        mMarkerCircle->setPen(Qt::DotLine);
        updateMarkerCircleColor();

        mMarkerCircle->setData(UBGraphicsItemData::ItemLayerType, QVariant(UBItemLayerType::Control));
        mMarkerCircle->setData(UBGraphicsItemData::itemLayerType, QVariant(itemLayerType::Eraiser));

        mTools << mMarkerCircle;
        UBGraphicsScene::addItem(mMarkerCircle);
    }
}

void UBGraphicsScene::createPenCircle()
{
    if (UBSettings::settings()->showPenPreviewCircle->get().toBool()) {
        mPenCircle = new QGraphicsEllipseItem();

        mPenCircle->setRect(QRect(0, 0, 0, 0));
        mPenCircle->setVisible(false);

        mPenCircle->setPen(Qt::DotLine);
        updatePenCircleColor();

        mPenCircle->setData(UBGraphicsItemData::ItemLayerType, QVariant(UBItemLayerType::Control));
        mPenCircle->setData(UBGraphicsItemData::itemLayerType, QVariant(itemLayerType::Eraiser));

        mTools << mPenCircle;
        UBGraphicsScene::addItem(mPenCircle);
    }
}

void UBGraphicsScene::updateEraserColor()
{
    if (!mEraser)
        return;

    if (mDarkBackground) {
        mEraser->setBrush(UBSettings::eraserBrushDarkBackground);
        mEraser->setPen(UBSettings::eraserPenDarkBackground);
    }

    else {
        mEraser->setBrush(UBSettings::eraserBrushLightBackground);
        mEraser->setPen(UBSettings::eraserPenLightBackground);
    }
}

void UBGraphicsScene::updateMarkerCircleColor()
{
    if (!mMarkerCircle)
        return;

    QPen mcPen = mMarkerCircle->pen();

    if (mDarkBackground) {
        mcPen.setColor(UBSettings::markerCirclePenColorDarkBackground);
        mMarkerCircle->setBrush(UBSettings::markerCircleBrushColorDarkBackground);
    }

    else {
        mcPen.setColor(UBSettings::markerCirclePenColorLightBackground);
        mMarkerCircle->setBrush(UBSettings::markerCircleBrushColorLightBackground);
    }

    mcPen.setStyle(Qt::DotLine);
    mMarkerCircle->setPen(mcPen);
}

void UBGraphicsScene::updatePenCircleColor()
{
    if (!mPenCircle)
        return;

    QPen mcPen = mPenCircle->pen();

    if (mDarkBackground) {
        mcPen.setColor(UBSettings::penCirclePenColorDarkBackground);
        mPenCircle->setBrush(UBSettings::penCircleBrushColorDarkBackground);
    }

    else {
        mcPen.setColor(UBSettings::penCirclePenColorLightBackground);
        mPenCircle->setBrush(UBSettings::penCircleBrushColorLightBackground);
    }

    mcPen.setStyle(Qt::DotLine);
    mPenCircle->setPen(mcPen);
}

void UBGraphicsScene::setToolCursor(int tool)
{
    if (tool == (int)UBStylusTool::Selector ||
            tool == (int)UBStylusTool::Text ||
            tool == (int)UBStylusTool::Play) {
        deselectAllItems();
        hideMarkerCircle();
        hidePenCircle();
    }

    if (mCurrentStroke && mCurrentStroke->polygons().empty()){
        delete mCurrentStroke;
        mCurrentStroke = NULL;
    }

}

void UBGraphicsScene::initStroke()
{
    mCurrentStroke = new UBGraphicsStroke(shared_from_this());
}
