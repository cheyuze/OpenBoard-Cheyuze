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




#include "UBBoardView.h"

#include <QtGlobal>
#include <QtGui>
#include <QtXml>
#include <QListView>
#include <QTimer>

#include "UBDrawingController.h"

#include "frameworks/UBGeometryUtils.h"
#include "frameworks/UBPlatformUtils.h"

#include "core/UBSettings.h"
#include "core/UBMimeData.h"
#include "core/UBApplication.h"
#include "core/UBSetting.h"
#include "core/UBPersistenceManager.h"
#include "core/UB.h"

#include "network/UBHttpGet.h"

#include "gui/UBStylusPalette.h"
#include "gui/UBRubberBand.h"
#include "gui/UBToolWidget.h"
#include "gui/UBResources.h"
#include "gui/UBMainWindow.h"
#include "gui/UBSnapIndicator.h"
#include "gui/UBDocumentThumbnailsView.h"

#include "board/UBBoardController.h"
#include "board/UBBoardPaletteManager.h"

#ifdef Q_OS_OSX
#include "core/UBApplicationController.h"
#include "desktop/UBDesktopAnnotationController.h"
#endif

#include "domain/UBGraphicsTextItem.h"
#include "domain/UBGraphicsPixmapItem.h"
#include "domain/UBGraphicsWidgetItem.h"
#include "domain/UBGraphicsPDFItem.h"
#include "domain/UBGraphicsPolygonItem.h"
#include "domain/UBItem.h"
#include "domain/UBGraphicsMediaItem.h"
#include "domain/UBGraphicsSvgItem.h"
#include "domain/UBGraphicsGroupContainerItem.h"
#include "domain/UBGraphicsStrokesGroup.h"
#include "domain/UBGraphicsItemDelegate.h"
#include "domain/UBGraphicsTextItemDelegate.h"

#include "document/UBDocumentProxy.h"

#include "tools/UBGraphicsRuler.h"
#include "tools/UBGraphicsAxes.h"
#include "tools/UBGraphicsCurtainItem.h"
#include "tools/UBGraphicsCompass.h"
#include "tools/UBGraphicsCache.h"
#include "tools/UBGraphicsTriangle.h"
#include "tools/UBGraphicsProtractor.h"

#include "core/memcheck.h"

UBBoardView::UBBoardView (UBBoardController* pController, QWidget* pParent, bool isControl, bool isDesktop)
    : QGraphicsView (pParent)
    , mController (pController)
    , mIsCreatingTextZone (false)
    , mIsCreatingSceneGrabZone (false)
    , mOkOnWidget(false)
    , _movingItem(nullptr)
    , suspendedMousePressEvent(NULL)
    , mLongPressInterval(350)
    , mIsDragInProgress(false)
    , mMultipleSelectionIsEnabled(false)
    , bIsControl(isControl)
    , bIsDesktop(isDesktop)
{
    init ();

    mFilterZIndex = false;
    /*
    mFilterZIndex = true;
    mStartLayer = UBItemLayerType::FixedBackground;
    mEndLayer = UBItemLayerType::Control;
    */


    mLongPressTimer.setInterval(mLongPressInterval);
    mLongPressTimer.setSingleShot(true);
}

UBBoardView::UBBoardView (UBBoardController* pController, int pStartLayer, int pEndLayer, QWidget* pParent, bool isControl, bool isDesktop)
    : QGraphicsView (pParent)
    , mController (pController)
    , _movingItem(nullptr)
    , suspendedMousePressEvent(NULL)
    , mLongPressInterval(350)
    , mIsDragInProgress(false)
    , mMultipleSelectionIsEnabled(false)
    , bIsControl(isControl)
    , bIsDesktop(isDesktop)
{
    init ();

    mStartLayer = pStartLayer;
    mEndLayer = pEndLayer;

    mFilterZIndex = true;

    mLongPressTimer.setInterval(mLongPressInterval);
    mLongPressTimer.setSingleShot(true);
}

UBBoardView::~UBBoardView ()
{
    if (qApp)
        qApp->removeEventFilter(this);

    if (suspendedMousePressEvent){
        delete suspendedMousePressEvent;
        suspendedMousePressEvent = NULL;
    }
}

void UBBoardView::init ()
{
    // One lifetime connection; ordinary short clicks stop the timer before
    // it fires and must not leave a growing list of pending connections.
    connect(&mLongPressTimer, &QTimer::timeout, this, &UBBoardView::longPressEvent);
    mInkRetry.setSingleShot(true);
    connect(&mInkRetry, &QTimer::timeout, this, [this] {
        // One trailing refresh after motion settles. A paint event for the
        // tip does not guarantee earlier portions of the drag are on screen.
        if (isVisible() && hasActiveStroke()) {
            mUnpaintedInk |= mPendingInk;
            const auto requested = mUnpaintedInk;
            viewport()->repaint(requested);
        } else {
            mUnpaintedInk = {};
        }
        mPendingInk = {};
    });
    connect (UBSettings::settings ()->boardPenPressureSensitive, SIGNAL (changed (QVariant)),
             this, SLOT (settingChanged (QVariant)));

    connect (UBSettings::settings ()->boardMarkerPressureSensitive, SIGNAL (changed (QVariant)),
             this, SLOT (settingChanged (QVariant)));

    connect (UBSettings::settings ()->boardUseHighResTabletEvent, SIGNAL (changed (QVariant)),
             this, SLOT (settingChanged (QVariant)));

    connect(mController, &UBBoardController::controlViewportChanged, this, [this](){
        if (scene())
        {
            scene()->controlViewportChanged();
        }
    });

    setOptimizationFlags (QGraphicsView::IndirectPainting | QGraphicsView::DontSavePainterState); // enable UBBoardView::drawItems filter
    setViewportUpdateMode(QGraphicsView::SmartViewportUpdate);
    setWindowFlags (Qt::FramelessWindowHint);
    setFrameStyle (QFrame::NoFrame);
    setRenderHints (QPainter::Antialiasing | QPainter::SmoothPixmapTransform | QPainter::TextAntialiasing);
    setVerticalScrollBarPolicy (Qt::ScrollBarAlwaysOff);
    setHorizontalScrollBarPolicy (Qt::ScrollBarAlwaysOff);
    setAcceptDrops (true);

    mTabletStylusIsPressed = false;
    mMouseButtonIsPressed = false;
    mMiddleButtonPanActive = false;
    mPendingStylusReleaseEvent = false;

    setCacheMode (QGraphicsView::CacheBackground);

    mUsingTabletEraser = false;
    mIsCreatingTextZone = false;
    mRubberBand = 0;
    mUBRubberBand = 0;

    mVirtualKeyboardActive = false;

    settingChanged (QVariant ());

    unsetCursor();

    setMovingItem(NULL);
    mWidgetMoved = false;

    if (bIsControl || bIsDesktop)
    {
        // Only the two interactive canvases observe application events. This
        // removes the transient laser when a palette or native dialog takes
        // over, without changing the user's selected tool or global cursor.
        qApp->installEventFilter(this);
        connect(UBDrawingController::drawingController(),
                &UBDrawingController::stylusToolChanged, this,
                [this](int tool) {
            setToolCursor(tool);
            if (tool == UBStylusTool::Pointer)
            {
                // Initialise after all scene/tool listeners have hidden their
                // previews. A tablet hover also refreshes the cursor, so this
                // must run on a tool change, not on every setToolCursor call.
                QTimer::singleShot(0, this, &UBBoardView::refreshLaserPointer);
            }
        });
    }
}

std::shared_ptr<UBGraphicsScene> UBBoardView::scene ()
{
    auto currentScene = dynamic_cast<UBGraphicsScene*>(QGraphicsView::scene());
    return currentScene ? currentScene->shared_from_this() : nullptr;
}

void UBBoardView::hideLaserPointer()
{
    if (auto currentScene = scene())
        currentScene->hideLaserPointer();

    const QCursor* overrideCursor = QApplication::overrideCursor();
    if (UBApplication::app()
            && UBDrawingController::drawingController()->stylusTool() == UBStylusTool::Pointer
            && overrideCursor && overrideCursor->shape() == Qt::BlankCursor)
    {
        // A hovering pen can own an application-wide cursor override. The
        // laser is already drawn by the canvas, so release only its blank
        // override over controls; never disturb a foreign wait/busy cursor.
        UBApplication::app()->setTabletCursorOverride(false);
    }
}

bool UBBoardView::updateLaserPointer(const QPointF& viewportPosition, bool resetTrail)
{
    if (!(bIsControl || bIsDesktop)
            || UBDrawingController::drawingController()->stylusTool() != UBStylusTool::Pointer)
        return false;

    const QPoint position = viewportPosition.toPoint();
    QWidget* hitWidget = QApplication::widgetAt(viewport()->mapToGlobal(position));
    if (!isVisible() || !isInteractive() || mMiddleButtonPanActive
            || !viewport()->rect().contains(position)
            || (hitWidget != viewport() && hitWidget != this)
            || QApplication::activePopupWidget() || QApplication::activeModalWidget())
    {
        hideLaserPointer();
        return true;
    }

    if (auto currentScene = scene())
    {
        viewport()->setCursor(Qt::BlankCursor);
        currentScene->showLaserPointer(viewportTransform().inverted().map(viewportPosition), resetTrail);
    }
    return true;
}

void UBBoardView::refreshLaserPointer()
{
    if ((bIsControl || bIsDesktop)
            && UBDrawingController::drawingController()->stylusTool() == UBStylusTool::Pointer)
        updateLaserPointer(viewport()->mapFromGlobal(QCursor::pos()), true);
}

QGraphicsItem* UBBoardView::selectorItemAt(const QPointF& viewportPosition)
{
    auto* currentScene = QGraphicsView::scene();
    if (!currentScene) return nullptr;
    const QTransform toViewport = viewportTransform();
    const QPointF point = toViewport.inverted().map(viewportPosition);
    auto* exact = currentScene->itemAt(point, toViewport);
    if (exact && (exact->type() == UBGraphicsDelegateFrame::Type
                  || exact->type() == DelegateButton::Type)) return exact;

    // This is a view-only pick tolerance, in logical screen pixels. Never
    // enlarge the document's shape()/boundingRect(): erasing, serialization
    // and export must continue to use the actual, unchanged thin geometry.
    QPainterPath probe;
    probe.addEllipse(viewportPosition, 6, 6);
    const QRectF search = toViewport.inverted().map(probe).boundingRect();
    QSet<UBGraphicsStrokesGroup*> visited;
    for (auto* candidate : currentScene->items(search, Qt::IntersectsItemBoundingRect,
                                               Qt::DescendingOrder, toViewport)) {
        UBGraphicsStrokesGroup* shape = nullptr;
        for (auto* owner = candidate; owner && !shape; owner = owner->parentItem())
            shape = dynamic_cast<UBGraphicsStrokesGroup*>(owner);
        // An exact foreground object remains an occluder. Do not offer a
        // hand/click on ink behind a picture or on controls above it.
        if (!shape && candidate == exact) return exact;
        if (!shape || visited.contains(shape)) continue;
        visited.insert(shape);
        const QTransform mapping = shape->deviceTransform(toViewport);
        QPainterPath hit = mapping.map(static_cast<QGraphicsItem*>(shape)->shape());
        const auto line = shape->editableLine();
        if (line.length() > .01) {
            // A dashed straight line is still one editable line, including
            // its gaps. Its picture-style rectangle is never used to pick.
            QPainterPath axis;
            axis.moveTo(mapping.map(line.p1()));axis.lineTo(mapping.map(line.p2()));
            QPainterPathStroker stroke;stroke.setWidth(1);
            hit.addPath(stroke.createStroke(axis));
        }
        if (hit.intersects(probe) || hit.contains(viewportPosition)) return shape;
    }
    return exact;
}

void UBBoardView::updateSelectorHover(const QPointF& viewportPosition)
{
    if (!bIsControl || bIsDesktop || !isInteractive()
            || UBDrawingController::drawingController()->stylusTool() != UBStylusTool::Selector)
        return;
    if (mShapeHoverCursorActive)
        setToolCursor(UBStylusTool::Selector);
    // Let native endpoint/resize/text controls own their more specific cursor
    // first, even for a one-pixel movement below the normal drag threshold.
    QMouseEvent hover(QEvent::MouseMove, viewportPosition,
                      viewport()->mapToGlobal(viewportPosition.toPoint()),
                      Qt::NoButton, Qt::NoButton, QApplication::keyboardModifiers());
    QGraphicsView::mouseMoveEvent(&hover);
    if (dynamic_cast<UBGraphicsStrokesGroup*>(selectorItemAt(viewportPosition))) {
        viewport()->setCursor(Qt::PointingHandCursor);
        mShapeHoverCursorActive = true;
    }
}

bool UBBoardView::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == viewport() && (bIsControl || bIsDesktop))
    {
        QPointF position;
        bool pointerEvent = false;
        switch (event->type())
        {
        case QEvent::MouseMove:
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonRelease:
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
            position = static_cast<QMouseEvent*>(event)->position();
#else
            position = static_cast<QMouseEvent*>(event)->localPos();
#endif
            pointerEvent = true;
            break;
        case QEvent::TabletMove:
        case QEvent::TabletPress:
        case QEvent::TabletRelease:
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
            position = static_cast<QTabletEvent*>(event)->position();
#else
            position = static_cast<QTabletEvent*>(event)->posF();
#endif
            pointerEvent = true;
            break;
        case QEvent::Enter:
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
            position = static_cast<QEnterEvent*>(event)->position();
#else
            position = viewport()->mapFromGlobal(QCursor::pos());
#endif
            pointerEvent = true;
            break;
        default:
            break;
        }
        if (pointerEvent && QRectF(viewport()->rect()).contains(position))
        {
            // Keep viewport, not scene, coordinates: toolbar/menu paste must
            // remain visible after panning, zooming or changing pages.
            mLastPointerViewportPosition = position;
            mHasPointerViewportPosition = true;
        }
    }

    if (UBDrawingController::drawingController()->stylusTool() != UBStylusTool::Pointer)
        return QGraphicsView::eventFilter(watched, event);

    const bool canvasEvent = watched == this || watched == viewport();
    switch (event->type())
    {
    case QEvent::MouseMove:
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonRelease:
    case QEvent::TabletMove:
    case QEvent::TabletPress:
    case QEvent::TabletRelease:
    case QEvent::Enter:
        if (!canvasEvent && qobject_cast<QWidget*>(watched))
            hideLaserPointer();
        break;
    case QEvent::Show:
        if (auto widget = qobject_cast<QWidget*>(watched))
        {
            if (widget != this && widget != window() && widget->isWindow())
                hideLaserPointer();
        }
        break;
    case QEvent::Hide:
    case QEvent::WindowDeactivate:
        if (canvasEvent || watched == window())
            hideLaserPointer();
        break;
    case QEvent::ApplicationDeactivate:
    case QEvent::TabletLeaveProximity:
        hideLaserPointer();
        break;
    default:
        break;
    }
    return QGraphicsView::eventFilter(watched, event);
}

QPointF UBBoardView::pastePosition() const
{
    const QRect bounds = viewport()->rect();
    QPointF position = mLastPointerViewportPosition;
    if (!mHasPointerViewportPosition)
    {
        position = viewport()->mapFromGlobal(QCursor::pos());
        if (!bounds.contains(position.toPoint()))
            position = bounds.center();
    }

    // A remembered pointer can be outside a subsequently resized viewport.
    position.setX(qBound(qreal(bounds.left()), position.x(), qreal(bounds.right())));
    position.setY(qBound(qreal(bounds.top()), position.y(), qreal(bounds.bottom())));
    return viewportTransform().inverted().map(position);
}


void UBBoardView::keyPressEvent (QKeyEvent *event)
{
    // send to the scene anyway
    QApplication::sendEvent (scene().get(), event);

    if (!event->isAccepted ())
    {
        //https://doc.qt.io/qt-6/qt.html#KeyboardModifier-enum
        // on macOS, Qt::KeypadModifier is set for arrow keys
        if (event->modifiers() == Qt::NoModifier || event->modifiers() == Qt::KeypadModifier)
        {
            switch (event->key ())
            {
            case Qt::Key_Up:
            case Qt::Key_PageUp:
            case Qt::Key_Left:
            {
                mController->previousScene ();
                break;
            }

            case Qt::Key_Down:
            case Qt::Key_PageDown:
            case Qt::Key_Right:
            case Qt::Key_Space:
            {
                mController->nextScene ();
                break;
            }

            case Qt::Key_Home:
            {
                mController->firstScene ();
                break;
            }
            case Qt::Key_End:
            {
                mController->lastScene ();
                break;
            }
            case Qt::Key_Insert:
            {
                mController->addScene ();
                break;
            }
            }
        }
        else if (event->modifiers () & Qt::ControlModifier) // keep only ctrl/cmd keys
        {
            switch (event->key ())
            {
            case Qt::Key_Plus:
            {
                mController->zoomIn ();
                event->accept ();
                break;
            }
            case Qt::Key_Minus:
            {
                mController->zoomOut ();
                event->accept ();
                break;
            }
            case Qt::Key_0:
            {
                mController->zoomRestore ();
                event->accept ();
                break;
            }
            case Qt::Key_Left:
            {
                mController->handScroll (-100, 0);
                event->accept ();
                break;
            }
            case Qt::Key_Right:
            {
                mController->handScroll (100, 0);
                event->accept ();
                break;
            }
            case Qt::Key_Up:
            {
                mController->handScroll (0, -100);
                event->accept ();
                break;
            }
            case Qt::Key_Down:
            {
                mController->handScroll (0, 100);
                event->accept ();
                break;
            }
            default:
            {
                // NOOP
            }
            }
        }
    }
}


bool UBBoardView::event (QEvent * e)
{
    // An in-flight stroke is not on the undo stack yet. Even the very first
    // stroke must handle Undo when the shared action is still disabled.
    if (bIsControl && (e->type() == QEvent::ShortcutOverride || e->type() == QEvent::KeyPress)
            && hasActiveStroke() && static_cast<QKeyEvent*>(e)->matches(QKeySequence::Undo)) {
        e->accept();
        if (e->type() == QEvent::KeyPress)
            mController->undo();
        return true;
    }
    if (bIsControl && (e->type() == QEvent::Hide || e->type() == QEvent::WindowDeactivate))
        finishActiveStroke();
    if ((bIsControl || bIsDesktop)
            && (e->type() == QEvent::Hide || e->type() == QEvent::WindowDeactivate))
        hideLaserPointer();
#ifdef Q_OS_WIN
    if (bIsDesktop && mTabletStylusIsPressed
            && (e->type() == QEvent::Hide || e->type() == QEvent::WindowDeactivate))
        forcedTabletRelease();
#endif

    if (e->type () == QEvent::Gesture)
    {
        QGestureEvent *gestureEvent = dynamic_cast<QGestureEvent *> (e);
        if (gestureEvent)
        {
            QSwipeGesture* swipe = dynamic_cast<QSwipeGesture*> (gestureEvent->gesture (Qt::SwipeGesture));
            if (swipe)
            {
                if (swipe->horizontalDirection () == QSwipeGesture::Left)
                {
                    mController->previousScene ();
                    gestureEvent->setAccepted (swipe, true);
                }

                if (swipe->horizontalDirection () == QSwipeGesture::Right)
                {
                    mController->nextScene ();
                    gestureEvent->setAccepted (swipe, true);
                }
            }
        }
    }

    return QGraphicsView::event (e);
}

bool UBBoardView::viewportEvent(QEvent* event)
{
    if (event->type() == QEvent::Leave && mShapeHoverCursorActive)
        setToolCursor(UBDrawingController::drawingController()->stylusTool());
    const bool handled = QGraphicsView::viewportEvent(event);
    if (event->type() == QEvent::Enter && (bIsControl || bIsDesktop)
            && !mMiddleButtonPanActive && !mMouseButtonIsPressed && !mTabletStylusIsPressed)
    {
        // Native window transitions and item hover can leave a stale viewport
        // cursor. Restore it on entry, after the base class, not on first click.
        // Keep graphics-item hover cursors in selection/interaction modes.
        const int tool = UBDrawingController::drawingController()->stylusTool();
        if (tool != UBStylusTool::Selector && tool != UBStylusTool::Play)
            setToolCursor(tool);

        if (tool == UBStylusTool::Selector) {
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
            updateSelectorHover(static_cast<QEnterEvent*>(event)->position());
#else
            updateSelectorHover(viewport()->mapFromGlobal(QCursor::pos()));
#endif
        }

        if (tool == UBStylusTool::Pointer)
        {
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
            updateLaserPointer(static_cast<QEnterEvent*>(event)->position(), true);
#else
            refreshLaserPointer();
#endif
        }
    }
    else if (event->type() == QEvent::Leave && (bIsControl || bIsDesktop))
        hideLaserPointer();
    return handled;
}

void UBBoardView::tabletEvent (QTabletEvent * event)
{
    UBDrawingController *dc = UBDrawingController::drawingController ();

#ifdef Q_OS_WIN
    if (bIsDesktop && scene() && isInteractive())
    {
        int tool = dc->stylusTool();
        // The desktop canvas is a separate transparent top-level window.
        // Keep a complete pen stroke in that window instead of depending on
        // a second, synthesized mouse gesture after the area dialog closes.
        const bool inkTool = tool == UBStylusTool::Pen || tool == UBStylusTool::Marker
                || tool == UBStylusTool::Eraser;
        if (inkTool || mTabletStylusIsPressed)
        {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
            const QPointF local = viewport()->mapFromGlobal(event->globalPosition());
#else
            const QPointF local = event->globalPosF() - QPointF(viewport()->mapToGlobal(QPoint()));
#endif
            const QPointF position = viewportTransform().inverted().map(local);
            const auto pressure = [&] {
                const bool usePressure = mUseHighResTabletEvent
                        && ((tool == UBStylusTool::Pen && mPenPressureSensitive)
                            || (tool == UBStylusTool::Marker && mMarkerPressureSensitive));
                return usePressure ? event->pressure() : 1.0;
            };
            if (event->type() == QEvent::TabletPress && event->button() == Qt::LeftButton)
            {
                QWidget *hit = childAt(viewport()->mapTo(this, local.toPoint()));
                if (hit != viewport())
                    return event->ignore(); // let palette buttons get mouse clicks
                forcedTabletRelease();
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
                const bool eraserTip = event->pointerType() == QPointingDevice::PointerType::Eraser;
#else
                const bool eraserTip = event->pointerType() == QTabletEvent::Eraser;
#endif
                if (eraserTip && tool != UBStylusTool::Eraser)
                {
                    dc->setStylusTool(UBStylusTool::Eraser);
                    mUsingTabletEraser = true;
                }
                else if (!eraserTip && mUsingTabletEraser)
                {
                    if (tool == UBStylusTool::Eraser)
                        dc->setStylusTool(dc->latestDrawingTool());
                    mUsingTabletEraser = false;
                }
                tool = dc->stylusTool();
                setToolCursor(tool);
                mTabletStylusIsPressed = true;
                scene()->inputDevicePress(position, pressure(), event->modifiers());
                return event->accept();
            }
            if (mTabletStylusIsPressed && event->type() == QEvent::TabletMove)
            {
                scene()->inputDeviceMove(position, pressure(), event->modifiers());
                return event->accept();
            }
            if (mTabletStylusIsPressed && event->type() == QEvent::TabletRelease
                    && event->button() == Qt::LeftButton)
            {
                scene()->inputDeviceRelease(static_cast<UBStylusTool::Enum>(tool), event->modifiers());
                mTabletStylusIsPressed = false;
                return event->accept();
            }
            return event->ignore();
        }
    }
#endif

    if (!mUseHighResTabletEvent && dc->stylusTool() != UBStylusTool::Pointer) {
        event->setAccepted (false);
        return;
    }

#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
    QPointF tabletPos = event->position();
#else
    QPointF tabletPos = event->posF();
#endif
    UBStylusTool::Enum currentTool = (UBStylusTool::Enum)dc->stylusTool ();

    if (event->type () == QEvent::TabletPress || event->type () == QEvent::TabletEnterProximity) {
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
        if (event->pointerType () == QPointingDevice::PointerType::Eraser) {
#else
        if (event->pointerType () == QTabletEvent::Eraser) {
#endif
            dc->setStylusTool (UBStylusTool::Eraser);
            mUsingTabletEraser = true;
        }
        else {
            if (mUsingTabletEraser && currentTool == UBStylusTool::Eraser)
                dc->setStylusTool (dc->latestDrawingTool ());

            mUsingTabletEraser = false;
        }
    }

    QPointF scenePos = viewportTransform ().inverted ().map (tabletPos);

    qreal pressure = 1.0;
    currentTool = (UBStylusTool::Enum)dc->stylusTool();

    if (currentTool == UBStylusTool::Pointer && (bIsControl || bIsDesktop))
    {
        // Laser hover is independent of pen pressure and contact. Accept the
        // tablet event so Qt does not also synthesize a duplicate mouse move.
        mMouseButtonIsPressed = false;
        mPendingStylusReleaseEvent = false;
        mTabletStylusIsPressed = false;
        setMovingItem(nullptr);
        mLongPressTimer.stop();
        if (mMiddleButtonPanActive
                && !event->buttons().testFlag(Qt::MiddleButton)
                && !QApplication::mouseButtons().testFlag(Qt::MiddleButton))
            mMiddleButtonPanActive = false;
        if (event->type() == QEvent::TabletLeaveProximity)
            hideLaserPointer();
        else if (event->type() == QEvent::TabletMove
                 || event->type() == QEvent::TabletPress
                 || event->type() == QEvent::TabletRelease)
            updateLaserPointer(tabletPos);
        event->accept();
        return;
    }

    if (((currentTool == UBStylusTool::Pen || currentTool == UBStylusTool::Line) && mPenPressureSensitive) ||
            (currentTool == UBStylusTool::Marker && mMarkerPressureSensitive))
        pressure = event->pressure ();
    else{
        //Explanation: rerouting to mouse event
        event->setAccepted (false);
        return;
    }

    bool acceptEvent = true;
#ifdef Q_OS_OSX
    //Work around #1388. After selecting annotation tool in desktop mode, annotation view appears on top when
    //using Mac OS X. In this case tablet event should send mouse event so as to let user interact with
    //stylus palette.
    Q_ASSERT(UBApplication::applicationController->uninotesController());
    if (UBApplication::applicationController->uninotesController()->drawingView() == this) {
        if (UBApplication::applicationController->uninotesController()->desktopPalettePath().contains(event->pos())) {
            acceptEvent = false;
        }
    }
#endif

    switch (event->type ()) {
    case QEvent::TabletPress: {
        if (bIsControl && mTabletStylusIsPressed)
            finishActiveStroke(); // A previous release may have been lost outside the window.
        mInkRetry.stop();
        mPendingInk = {};
        mUnpaintedInk = {};
        mTabletStylusIsPressed = true;
        scene()->inputDevicePress (scenePos, pressure, event->modifiers());

        break;
    }
    case QEvent::TabletMove: {
        if (mTabletStylusIsPressed)
            scene ()->inputDeviceMove (scenePos, pressure, event->modifiers());

        acceptEvent = false; // rerouted to mouse move

        break;

    }
    case QEvent::TabletRelease: {
        if (bIsControl && !mTabletStylusIsPressed)
            break; // An interruption already committed that contact.
        UBStylusTool::Enum currentTool = (UBStylusTool::Enum)dc->stylusTool ();
        scene ()->setToolCursor (currentTool);
        setToolCursor (currentTool);

        scene ()->inputDeviceRelease (currentTool, event->modifiers());

        mPendingStylusReleaseEvent = false;

        mTabletStylusIsPressed = false;
        mMouseButtonIsPressed = false;

        break;
    }
    default: {
        //NOOP - avoid compiler warning
    }
    }

    // ignore mouse press and mouse move tablet event so that it is rerouted to mouse events,
    // documented in QTabletEvent Class Reference:
    /* The event handler QWidget::tabletEvent() receives all three types of tablet events.
     Qt will first send a tabletEvent then, if it is not accepted, it will send a mouse event. */
    //
    // This is a workaround to the fact that tablet event are not delivered to child widget (like palettes)
    //

    event->setAccepted (acceptEvent);

}

bool UBBoardView::itemIsLocked(QGraphicsItem *item)
{
    if (!item)
        return false;

    return item->data(UBGraphicsItemData::ItemLocked).toBool();
}

bool UBBoardView::itemHaveParentWithType(QGraphicsItem *item, int type)
{
    if (!item)
        return false;

    if (type == item->type())
        return true;

    return itemHaveParentWithType(item->parentItem(), type);

}

bool UBBoardView::isUBItem(QGraphicsItem *item)
{
    if ((UBGraphicsItemType::UserTypesCount > item->type()) && (item->type() > QGraphicsItem::UserType))
        return true;

    return false;
}

bool UBBoardView::isCppTool(QGraphicsItem *item)
{
    return (item->type() == UBGraphicsItemType::CompassItemType
            || item->type() == UBGraphicsItemType::RulerItemType
            || item->type() == UBGraphicsItemType::AxesItemType
            || item->type() == UBGraphicsItemType::ProtractorItemType
            || item->type() == UBGraphicsItemType::TriangleItemType
            || item->type() == UBGraphicsItemType::CurtainItemType);
}

void UBBoardView::handleItemsSelection(QGraphicsItem *item)
{
    // we need to select new pressed itemOnBoard and deselect all other items.
    // the trouble is in:
    //                  some items can has parents (groupped items or strokes, or strokes in groups).
    //                  some items is already selected and we don't need to reselect them
    //
    // item selection managed by QGraphicsView::mousePressEvent(). It should be called later.

    if (item)
    {
        //  item has group as first parent - it is any item or UBGraphicsStrokesGroup.
        if (getMovingItem())
        {
            if (getMovingItem()->parentItem())
            {
                if(item->parentItem() && UBGraphicsGroupContainerItem::Type == getMovingItem()->parentItem()->type())
                    return;
            }
        }

        // delegate buttons shouldn't selected
        if (DelegateButton::Type == item->type())
            return;

        // click on svg items (images on Frame) shouldn't change selection.
        if (QGraphicsSvgItem::Type == item->type())
            return;

        // Delegate frame shouldn't selected
        if (UBGraphicsDelegateFrame::Type == item->type())
            return;


        // if we need to uwe multiple selection - we shouldn't deselect other items.
        if (!isMultipleSelectionEnabled())
        {
            // here we need to determine what item is pressed. We should work
            // only with UB items.
            if ((UBGraphicsItemType::UserTypesCount > item->type()) && (item->type() > QGraphicsItem::UserType))
            {
                scene()->deselectAllItemsExcept(item);
                scene()->updateSelectionFrame();

                // calculate initial corner points
                mCornerPoints.clear();
                const auto bounds = UBGraphicsScene::itemRect(item);
                mCornerPoints << item->mapToScene(bounds.topLeft());
                mCornerPoints << item->mapToScene(bounds.topRight());
                mCornerPoints << item->mapToScene(bounds.bottomLeft());
                mCornerPoints << item->mapToScene(bounds.bottomRight());
            }
        }
    }
}

bool UBBoardView::itemShouldReceiveMousePressEvent(QGraphicsItem *item)
{
    /*
Some items should receive mouse press events averytime,
some items should receive that events when they are selected,
some items shouldn't receive mouse press events at mouse press, but should receive them at mouse release (suspended mouse press event)

Here we determines cases when items should to get mouse press event at pressing on mouse.
*/

    if (!item)
        return true;

    // for now background objects is not interactable, but it can be deprecated for some items in the future.
    if (item == scene()->backgroundObject())
        return false;

    // some behavior depends on current tool.
    UBStylusTool::Enum currentTool = (UBStylusTool::Enum)UBDrawingController::drawingController()->stylusTool();

    switch(item->type())
    {
    case UBGraphicsProtractor::Type:
    case UBGraphicsRuler::Type:
    case UBGraphicsAxes::Type:
    case UBGraphicsTriangle::Type:
    case UBGraphicsCompass::Type:
    case UBGraphicsCache::Type:
        return true;
    case UBGraphicsDelegateFrame::Type:
        if (currentTool == UBStylusTool::Play)
            return false;
        return true;
    case UBGraphicsPixmapItem::Type:
    case UBGraphicsSvgItem::Type:
        if (currentTool == UBStylusTool::Play)
            return true;
        if (item->isSelected())
            return true;
        else
            return false;
    case DelegateButton::Type:
        return true;

    case UBGraphicsMediaItem::Type:
    case UBGraphicsVideoItem::Type:
    case UBGraphicsAudioItem::Type:
        return false;

    case UBGraphicsTextItem::Type:
        if (currentTool == UBStylusTool::Play)
            return true;
        if ((currentTool == UBStylusTool::Selector) && item->isSelected())
            return true;
        if ((currentTool == UBStylusTool::Selector) && item->parentItem() && item->parentItem()->isSelected())
            return true;
        if (currentTool != UBStylusTool::Selector)
            return false;
        break;

    case UBGraphicsItemType::StrokeItemType:
        if (currentTool == UBStylusTool::Play || currentTool == UBStylusTool::Selector)
            return true;
        break;
    // Groups shouldn't reacts on any presses and moves for Play tool.
    case UBGraphicsGroupContainerItem::Type:
        if(currentTool == UBStylusTool::Play)
        {
            setMovingItem(NULL);
            return true;
        }
        return false;
        break;
    case QGraphicsProxyWidget::Type:
        return true;

    case UBGraphicsWidgetItem::Type:
        if (currentTool == UBStylusTool::Selector && item->parentItem() && item->parentItem()->isSelected())
            return true;
        if (currentTool == UBStylusTool::Selector && item->isSelected())
            return true;
        if (currentTool == UBStylusTool::Play)
            return true;
        return false;
        break;
    }

    return !isUBItem(item); // standard behavior of QGraphicsScene for not UB items. UB items should be managed upper.
}

bool UBBoardView::itemShouldReceiveSuspendedMousePressEvent(QGraphicsItem *item)
{
    if (!item)
        return false;

    if (item == scene()->backgroundObject())
        return false;

    UBStylusTool::Enum currentTool = (UBStylusTool::Enum)UBDrawingController::drawingController()->stylusTool();

    switch(item->type())
    {
    case UBGraphicsPixmapItem::Type:
    case UBGraphicsSvgItem::Type:
    case UBGraphicsTextItem::Type:
    case UBGraphicsWidgetItem::Type:
        if (currentTool == UBStylusTool::Selector && !item->isSelected() && item->parentItem())
            return true;
        if (currentTool == UBStylusTool::Selector && item->isSelected())
            return true;
        break;

    case DelegateButton::Type:
    case UBGraphicsMediaItem::Type:
    case UBGraphicsVideoItem::Type:
    case UBGraphicsAudioItem::Type:
        return true;
    }

    return false;

}

bool UBBoardView::itemShouldBeMoved(QGraphicsItem *item)
{
    if (!item)
        return false;

    if (item == scene()->backgroundObject())
        return false;

    if (!(mMouseButtonIsPressed || mTabletStylusIsPressed))
        return false;

    if (getMovingItem())
    {
        if (getMovingItem()->data(UBGraphicsItemData::ItemLocked).toBool())
            return false;

        if (getMovingItem()->parentItem())
        {
            if (UBGraphicsGroupContainerItem::Type == getMovingItem()->parentItem()->type() && !getMovingItem()->isSelected() && getMovingItem()->parentItem()->isSelected())
                return false;
        }
    }

    UBStylusTool::Enum currentTool = (UBStylusTool::Enum)UBDrawingController::drawingController()->stylusTool();

    switch(item->type())
    {
    case UBGraphicsCurtainItem::Type:
    case UBGraphicsGroupContainerItem::Type:
        return true;

    case UBGraphicsWidgetItem::Type:
        if(currentTool == UBStylusTool::Selector && item->isSelected())
            return false;
        if(currentTool == UBStylusTool::Play)
            return false;
        Q_FALLTHROUGH();

    case UBGraphicsSvgItem::Type:
    case UBGraphicsPixmapItem::Type:
        if (currentTool == UBStylusTool::Play || !item->isSelected())
            return true;
        if (item->isSelected())
            return false;
        Q_FALLTHROUGH();

    case UBGraphicsMediaItem::Type:
    case UBGraphicsVideoItem::Type:
    case UBGraphicsAudioItem::Type:
    case UBGraphicsStrokesGroup::Type:
        return true;

    case UBGraphicsTextItem::Type:
        if (currentTool == UBStylusTool::Play)
            return true;
        else
            return !item->isSelected();
    }

    return false;
}


QGraphicsItem* UBBoardView::determineItemToPress(QGraphicsItem *item)
{
    if(item)
    {
        UBStylusTool::Enum currentTool = (UBStylusTool::Enum)UBDrawingController::drawingController()->stylusTool();

        // if item is on group and group is not selected - group should take press.
        if (UBStylusTool::Selector == currentTool
                && item->parentItem()
                && UBGraphicsGroupContainerItem::Type == item->parentItem()->type()
                && !item->parentItem()->isSelected())
            return item->parentItem();

        // items like polygons placed in two groups nested, so we need to recursive call.
        if(item->parentItem() && UBGraphicsStrokesGroup::Type == item->parentItem()->type())
            return determineItemToPress(item->parentItem());
    }

    return item;
}

// determine item to interacts: item self or it's container.
QGraphicsItem* UBBoardView::determineItemToMove(QGraphicsItem *item)
{
    if(item)
    {
        UBStylusTool::Enum currentTool = (UBStylusTool::Enum)UBDrawingController::drawingController()->stylusTool();

        //W3C widgets should take mouse move events from play tool.
        if ((UBStylusTool::Play == currentTool) && (UBGraphicsWidgetItem::Type == item->type()))
            return item;

        // if item is in group
        if(item->parentItem() && UBGraphicsGroupContainerItem::Type == item->parentItem()->type())
        {
            // play tool should move groups by any element
            if (UBStylusTool::Play == currentTool && item->parentItem()->isSelected())
                return item->parentItem();

            // groups should should be moved instead of strokes groups
            if (UBGraphicsStrokesGroup::Type == item->type())
                return item->parentItem();

            // selected groups should be moved by moving any element
            if (item->parentItem()->isSelected())
                return item;

            if (item->isSelected())
                return NULL;

            return item->parentItem();
        }

        // items like polygons placed in two groups nested, so we need to recursive call.
        if(item->parentItem() && UBGraphicsStrokesGroup::Type == item->parentItem()->type())
            return determineItemToMove(item->parentItem());
    }

    return item;
}

void UBBoardView::handleItemMousePress(QMouseEvent *event)
{
    mLastPressedMousePos = mapToScene(event->pos());
    mFirstPressedMousePos = mLastPressedMousePos;

    // Determining item who will take mouse press event
    //all other items will be deselected and if all item will be deselected, then
    // wrong item can catch mouse press. because selected items placed on the top
    setMovingItem(determineItemToPress(getMovingItem()));
    handleItemsSelection(getMovingItem());

    if (mTolerantShapePress && getMovingItem()) {
        // There is no exact Qt hit at this point, so native dispatch would
        // deselect the intended shape and send the click to the background.
        if (auto* item = dynamic_cast<UBGraphicsItem*>(getMovingItem()))
            item->Delegate()->startUndoStep();
        if (!isMultipleSelectionEnabled()) getMovingItem()->setSelected(true);
        return;
    }

    if (isMultipleSelectionEnabled())
        return;

    if (itemShouldReceiveMousePressEvent(getMovingItem())){
        QGraphicsView::mousePressEvent (event);

#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
        QPointF eventPosition = event->position();
#else
        QPointF eventPosition = event->localPos();
#endif
        QGraphicsItem* item = determineItemToPress(scene()->itemAt(this->mapToScene(eventPosition.toPoint()), transform()));
        //use QGraphicsView::transform() to use not deprecated QGraphicsScene::itemAt() method

        // NOTE @letsfindaway obsolete, probably from UBThumbnailProxyWidget
        if (item && (item->type() == QGraphicsProxyWidget::Type) && item->parentObject() && item->parentObject()->type() != QGraphicsProxyWidget::Type)
        {
            //Clean up children
            QList<QGraphicsItem*> children = item->childItems();

            for( QList<QGraphicsItem*>::iterator it = children.begin(); it != children.end(); ++it )
                if ((*it)->pos().x() < 0 || (*it)->pos().y() < 0)
                    (*it)->setPos(0,item->boundingRect().size().height());
        }
    }
    else
    {
        if (getMovingItem())
        {
            UBGraphicsItem *graphicsItem = dynamic_cast<UBGraphicsItem*>(getMovingItem());
            if (graphicsItem)
                graphicsItem->Delegate()->startUndoStep();

            getMovingItem()->clearFocus();
        }

        if (suspendedMousePressEvent)
        {
            delete suspendedMousePressEvent;
            suspendedMousePressEvent = NULL;
        }

        if (itemShouldReceiveSuspendedMousePressEvent(getMovingItem()))
        {
#if (QT_VERSION >= QT_VERSION_CHECK(6, 4, 0))
            suspendedMousePressEvent = new QMouseEvent(event->type(), event->position(), event->globalPosition(), event->button(), event->buttons(), event->modifiers());
#elif (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
            suspendedMousePressEvent = new QMouseEvent(event->type(), event->position(), event->button(), event->buttons(), event->modifiers());
#else
            suspendedMousePressEvent = new QMouseEvent(event->type(), event->pos(), event->button(), event->buttons(), event->modifiers());
#endif
        }
    }
}

void UBBoardView::handleItemMouseMove(QMouseEvent *event)
{
    // determine item to move (maybee we need to move group of item or his parent.
    setMovingItem(determineItemToMove(getMovingItem()));

    // items should be moved not every mouse move.
    if (getMovingItem() && itemShouldBeMoved(getMovingItem()) && (mMouseButtonIsPressed || mTabletStylusIsPressed))
    {
        QPointF scenePos = mapToScene(event->pos());
        auto movingItem = getMovingItem();
        QPointF newPos = movingItem->pos() + scenePos - mLastPressedMousePos;
        movingItem->setPos(newPos);

        // snap to grid
        if (scene()->isSnapping())
        {
            QPointF moved = scenePos - mFirstPressedMousePos;
            std::vector<QPointF> corners;

            for (const auto& cornerPoint : mCornerPoints)
            {
                corners.push_back(cornerPoint + moved);
            }

            int snapIndex;
            QPointF snapVector = scene()->snap(corners, &snapIndex);
            Qt::Corner corner = Qt::Corner(snapIndex);

            if (!snapVector.isNull())
            {
                auto* view = UBApplication::boardController->controlView();
                const auto angle = QLineF{corners.at(0), corners.at(1)}.angle();
                view->updateSnapIndicator(corner, corners.at(snapIndex) + snapVector, angle);
            }

            newPos += snapVector;
            movingItem->setPos(newPos);

            mLastPressedMousePos = scenePos + snapVector;
        }
        else
        {
            mLastPressedMousePos = scenePos;
        }

        mWidgetMoved = true;
        event->accept();
    }
    else
    {
        QPointF posBeforeMove;
        QPointF posAfterMove;

        if (getMovingItem())
        {
            posBeforeMove = getMovingItem()->pos();
            QGraphicsView::mouseMoveEvent (event);
            // At the end of a d'n'd, QGraphicsView::mouseMoveEvent triggers dropEvent, setting moving item to null
            // so we must check movingItem again
            if (getMovingItem())
                posAfterMove = getMovingItem()->pos();
        }
        else
        {
            if (!mMouseButtonIsPressed)
            {
                QGraphicsView::mouseMoveEvent(event);
            }
        }

        mWidgetMoved = ((posAfterMove-posBeforeMove).manhattanLength() != 0);

        // a cludge for terminate moving of w3c widgets.
        // in some cases w3c widgets catches mouse move and doesn't sends that events to web page,
        // at simple - in google map widget - mouse move events doesn't comes to web page from rectangle of wearch bar on bottom right corner of widget.
        if (getMovingItem())
        {
            if (mWidgetMoved && UBGraphicsW3CWidgetItem::Type == getMovingItem()->type())
                getMovingItem()->setPos(posBeforeMove);
        }
    }
}

void UBBoardView::rubberItems()
{
    if (mUBRubberBand)
        mRubberedItems = items(mUBRubberBand->geometry());

    foreach(QGraphicsItem *item, mRubberedItems)
    {
        if (item->parentItem() && UBGraphicsGroupContainerItem::Type == item->parentItem()->type())
            mRubberedItems.removeOne(item);
    }
}

void UBBoardView::moveRubberedItems(QPointF movingVector)
{
    QRectF invalidateRect = scene()->itemsBoundingRect();

    foreach (QGraphicsItem *item, mRubberedItems)
    {

        if (item->type() == UBGraphicsW3CWidgetItem::Type
                || item->type() == UBGraphicsPixmapItem::Type
                || item->type() == UBGraphicsMediaItem::Type
                || item->type() == UBGraphicsVideoItem::Type
                || item->type() == UBGraphicsAudioItem::Type
                || item->type() == UBGraphicsSvgItem::Type
                || item->type() == UBGraphicsTextItem::Type
                || item->type() == UBGraphicsStrokesGroup::Type
                || item->type() == UBGraphicsGroupContainerItem::Type)
        {
            item->setPos(item->pos()+movingVector);
        }
    }

    scene()->invalidate(invalidateRect);
}

void UBBoardView::setMultiselection(bool enable)
{
    mMultipleSelectionIsEnabled = enable;
}

void UBBoardView::updateSnapIndicator(Qt::Corner corner, QPointF snapPoint, double angle)
{
    if (!mSnapIndicator)
    {
        mSnapIndicator = new UBSnapIndicator(this);
        mSnapIndicator->resize(120, 120);
    }

    mSnapIndicator->appear(corner, snapPoint, angle);
}

void UBBoardView::setBoxing(const QMargins& margins)
{
    mMargins = margins;
}

// work around for handling tablet events on MAC OS with Qt 4.8.0 and above
#if defined(Q_OS_OSX)
bool UBBoardView::directTabletEvent(QEvent *event)
{
    QTabletEvent *tEvent = static_cast<QTabletEvent *>(event);
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
    const QPointingDevice *device = dynamic_cast<const QPointingDevice*>(tEvent->device());
    tEvent = new QTabletEvent(tEvent->type()
                              , device
                              , mapFromGlobal(tEvent->pos())
                              , tEvent->globalPos()
                              , tEvent->pressure()
                              , tEvent->xTilt()
                              , tEvent->yTilt()
                              , tEvent->tangentialPressure()
                              , tEvent->rotation()
                              , tEvent->z()
                              , tEvent->modifiers()
                              , tEvent->button()
                              , tEvent->buttons());
#else
    tEvent = new QTabletEvent(tEvent->type()
                              , mapFromGlobal(tEvent->pos())
                              , tEvent->globalPos()
                              , tEvent->device()
                              , tEvent->pointerType()
                              , tEvent->pressure()
                              , tEvent->xTilt()
                              , tEvent->yTilt()
                              , tEvent->tangentialPressure()
                              , tEvent->rotation()
                              , tEvent->z()
                              , tEvent->modifiers()
                              , tEvent->uniqueId());
#endif

    if (geometry().contains(tEvent->pos()))
    {
        if (NULL == widgetForTabletEvent(this->parentWidget(), tEvent->pos()))
        {
            tabletEvent(tEvent);
            return true;
        }
    }
    return false;
}

QWidget *UBBoardView::widgetForTabletEvent(QWidget *w, const QPoint &pos)
{
    Q_ASSERT(w);

    // it should work that, but it doesn't. So we check if it is control view.
    //UBBoardView *board = qobject_cast<UBBoardView *>(w);
    UBBoardView *board = UBApplication::boardController->controlView();

    QWidget *childAtPos = NULL;

    QList<QObject *> childs = w->children();
    foreach(QObject *child, childs)
    {
        QWidget *childWidget = qobject_cast<QWidget *>(child);
        if (childWidget)
        {
            if (childWidget->isVisible() && childWidget->geometry().contains(pos))
            {
                QWidget *lastChild = widgetForTabletEvent(childWidget, pos);

                if (board && board->viewport() == lastChild)
                    continue;

                if (NULL != lastChild)
                    childAtPos = lastChild;
                else
                    childAtPos = childWidget;

                break;
            }
            else
                childAtPos = NULL;
        }
    }
    return childAtPos;
}
#endif

void UBBoardView::longPressEvent()
{
    UBDrawingController *drawingController = UBDrawingController::drawingController();
    UBStylusTool::Enum currentTool = (UBStylusTool::Enum)UBDrawingController::drawingController ()->stylusTool ();

    if (UBStylusTool::Selector == currentTool)
    {
        drawingController->setStylusTool(UBStylusTool::Play);
    }
    else
        if (currentTool == UBStylusTool::Play)
        {
            drawingController->setStylusTool(UBStylusTool::Selector);
        }
        else
            if (UBStylusTool::Eraser == currentTool)
            {
                UBApplication::boardController->paletteManager()->toggleErasePalette(true);
            }

}

void UBBoardView::mousePressEvent (QMouseEvent *event)
{
    if (!bIsControl && !bIsDesktop) {
        event->ignore();
        return;
    }

    mIsDragInProgress = false;
    mTolerantShapePress = false;

    if (isAbsurdPoint (event->pos ())) {
        event->accept ();
        return;
    }

    // Holding the mouse wheel temporarily pans the page without changing the
    // selected stylus tool. Releasing it restores that tool's cursor.
    if (event->button() == Qt::MiddleButton && isInteractive())
    {
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
        mPreviousPoint = event->position();
#else
        mPreviousPoint = event->localPos();
#endif
        mMiddleButtonPanActive = true;
        hideLaserPointer();
        viewport()->setCursor(QCursor(Qt::ClosedHandCursor));
        event->accept();
        return;
    }

    if (UBDrawingController::drawingController()->stylusTool() == UBStylusTool::Pointer
            && isInteractive())
    {
        mMouseButtonIsPressed = false;
        mPendingStylusReleaseEvent = false;
        mTabletStylusIsPressed = false;
        setMovingItem(nullptr);
        mLongPressTimer.stop();
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
        updateLaserPointer(event->position());
#else
        updateLaserPointer(event->localPos());
#endif
        event->accept();
        return;
    }

    setMultiselection(event->modifiers() & Qt::ControlModifier);

#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
    QPointF eventPosition = event->position();
#else
    QPointF eventPosition = event->localPos();
#endif
    mMouseDownPos = eventPosition.toPoint();

    setMovingItem(scene()->itemAt(this->mapToScene(eventPosition.toPoint()), QTransform()));

    if (event->button () == Qt::LeftButton && isInteractive())
    {
        int currentTool = (UBStylusTool::Enum)UBDrawingController::drawingController ()->stylusTool ();
        if (!mTabletStylusIsPressed) {
            mInkRetry.stop();
            mPendingInk = {};
            mUnpaintedInk = {};
            mMouseButtonIsPressed = true;
        }

        switch (currentTool) {
        case UBStylusTool::ZoomIn :
            mController->zoomIn (mapToScene (event->pos ()));
            event->accept();
            break;

        case UBStylusTool::ZoomOut :
            mController->zoomOut (mapToScene (event->pos ()));
            event->accept();
            break;

        case UBStylusTool::Hand :
            viewport()->setCursor(QCursor (Qt::ClosedHandCursor));
            mPreviousPoint = eventPosition;
            event->accept();
            break;

        case UBStylusTool::Selector :
        case UBStylusTool::Play :
            if (bIsDesktop) {
                event->ignore();
                return;
            }

            if (scene()->backgroundObject() == getMovingItem())
                setMovingItem(NULL);

            if (currentTool == UBStylusTool::Selector) {
                auto* target = selectorItemAt(eventPosition);
                if (dynamic_cast<UBGraphicsStrokesGroup*>(target)
                        && determineItemToPress(target) != determineItemToPress(getMovingItem())) {
                    mTolerantShapePress = true;
                    setMovingItem(target);
                }
            }

            if (!getMovingItem() && !mController->cacheIsVisible())
                mLongPressTimer.start();

            handleItemMousePress(event);
            event->accept();
            break;

        case UBStylusTool::Text : {
            if (dynamic_cast<UBGraphicsTextItem*>(getMovingItem()))
            {
                mIsCreatingTextZone = false;
                UBDrawingController::drawingController()->setStylusTool(UBStylusTool::Selector);
                QGraphicsView::mousePressEvent (event);
            }
            else
            {
                scene()->deselectAllItems();

                if (!mRubberBand)
                    mRubberBand = new UBRubberBand (QRubberBand::Rectangle, this);
                mRubberBand->setGeometry (QRect (mMouseDownPos, QSize ()));
                mRubberBand->show();
                mIsCreatingTextZone = true;

                event->accept ();
            }
        } break;

        case UBStylusTool::Capture :
            scene ()->deselectAllItems ();

            if (!mRubberBand)
                mRubberBand = new UBRubberBand (QRubberBand::Rectangle, this);

            mRubberBand->setGeometry (QRect (mMouseDownPos, QSize ()));
            mRubberBand->show ();
            mIsCreatingSceneGrabZone = true;

            event->accept ();
            break;

        default:
            if (currentTool == UBStylusTool::Line
                    && UBDrawingController::drawingController()->lineGeometryMode()
                       == UBDrawingController::PolygonGeometry)
            {
                // itemAt() above can resolve to the live segment ending at the
                // pointer.  Adding this vertex rebuilds (and deletes) that
                // preview, so drop the tracked item while it is still valid.
                // Otherwise the release event dereferences a stale pointer.
                setMovingItem(nullptr);
                mMouseButtonIsPressed = false;
                scene()->addPolygonVertex(mapToScene(
                        UBGeometryUtils::pointConstrainedInRect(event->pos(), rect())));
                event->accept();
                break;
            }
            if (UBDrawingController::drawingController()->activeRuler() == nullptr) {
                if (currentTool == UBStylusTool::Pen || currentTool == UBStylusTool::Line)
                    viewport()->setCursor(UBResources::resources()->penCursor);
                else
                    viewport()->setCursor(QCursor(Qt::BlankCursor));
            }
            if (scene () && !mTabletStylusIsPressed) {
                if (currentTool == UBStylusTool::Eraser) {
                    mLongPressTimer.start();
                }
                scene()->inputDevicePress(mapToScene(UBGeometryUtils::pointConstrainedInRect(event->pos(), rect())), 1., event->modifiers());
            }
            event->accept ();
        }
    }
    else if (event->button () == Qt::RightButton && isInteractive())
    {
        // forward right-click events to items
        int currentTool = (UBStylusTool::Enum)UBDrawingController::drawingController ()->stylusTool ();

        if (currentTool == UBStylusTool::Line
                && UBDrawingController::drawingController()->lineGeometryMode()
                   == UBDrawingController::PolygonGeometry)
        {
            // The hover-preview item may currently be tracked as the moving
            // item. Clear that reference while the preview still exists;
            // finishPolygonDrawing() replaces the preview with committed
            // items, so clearing it afterwards could dereference a deleted
            // graphics item.
            setMovingItem(nullptr);
            if (scene())
                scene()->finishPolygonDrawing();
            event->accept();
            return;
        }

        switch (currentTool)
        {
        case UBStylusTool::Selector :
        case UBStylusTool::Play :
        {
            if (bIsDesktop) {
                event->ignore();
                return;
            }

            // Calling handleItemMousePress on a text item ends in the item being deselected, so the context menu becomes inoprent.
            // Could not find why in handleItemMousePress, so we simply make an exception for text items here
            UBGraphicsTextItem* textItem = dynamic_cast<UBGraphicsTextItem*>(getMovingItem());
            if (!textItem)
            {
                handleItemMousePress(event);
                event->accept();
            }
            break;
        }
        default:
            break;
        }
    }
}


void UBBoardView::mouseMoveEvent (QMouseEvent *event)
{
    //    static QTime lastCallTime;
    //    if (!lastCallTime.isNull()) {
    //        qDebug() << "time interval is " << lastCallTime.msecsTo(QTime::currentTime());
    //    }

    //  QTime mouseMoveTime = QTime::currentTime();
    // Native popups or a window switch may consume the release event. The
    // current button state is authoritative when pointer motion resumes.
    if (mMiddleButtonPanActive && !event->buttons().testFlag(Qt::MiddleButton))
    {
        mMiddleButtonPanActive = false;
        setToolCursor(UBDrawingController::drawingController()->stylusTool());
    }

    if (mMiddleButtonPanActive)
    {
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
        const QPointF eventPosition = event->position();
#else
        const QPointF eventPosition = event->localPos();
#endif
        mController->handScroll(eventPosition.x() - mPreviousPoint.x(),
                eventPosition.y() - mPreviousPoint.y());
        mPreviousPoint = eventPosition;
        event->accept();
        return;
    }

    // Hover must run before the drag-distance gate: the laser is a transient
    // presentation tool, not a stroke, selection or mouse-button gesture.
    if (!(bIsControl || bIsDesktop)
            && UBDrawingController::drawingController()->stylusTool() == UBStylusTool::Pointer)
    {
        event->ignore();
        return;
    }
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
    if (updateLaserPointer(event->position()))
#else
    if (updateLaserPointer(event->localPos()))
#endif
    {
        event->accept();
        return;
    }

    if (bIsControl && !bIsDesktop && !event->buttons()
            && !mMouseButtonIsPressed && !mTabletStylusIsPressed
            && UBDrawingController::drawingController()->stylusTool() == UBStylusTool::Selector) {
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
        updateSelectorHover(event->position());
#else
        updateSelectorHover(event->localPos());
#endif
        event->accept();
        return;
    }

    if(!mIsDragInProgress && ((mapToScene(event->pos()) - mLastPressedMousePos).manhattanLength() < QApplication::startDragDistance())) {
        return;
    }

    mIsDragInProgress = true;
    mWidgetMoved = true;
    mLongPressTimer.stop();

    if (isAbsurdPoint (event->pos ())) {
        event->accept ();
        return;
    }

    if ((UBDrawingController::drawingController()->isDrawingTool()) && !mMouseButtonIsPressed)
        QGraphicsView::mouseMoveEvent(event);

    int currentTool = static_cast<int>(UBDrawingController::drawingController()->stylusTool());
    switch (currentTool) {

    case UBStylusTool::Hand : {
        if (!mMouseButtonIsPressed && !mTabletStylusIsPressed) {
            break;
        }
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
        QPointF eventPosition = event->position();
#else
        QPointF eventPosition = event->localPos();
#endif
        qreal dx = eventPosition.x () - mPreviousPoint.x ();
        qreal dy = eventPosition.y () - mPreviousPoint.y ();
        mController->handScroll (dx, dy);
        mPreviousPoint = eventPosition;
        event->accept ();
    } break;

    case UBStylusTool::Selector :
    case UBStylusTool::Play : {
        if (bIsDesktop) {
            event->ignore();
            return;
        }

        bool rubberMove = (currentTool != (UBStylusTool::Play))
                && (mMouseButtonIsPressed || mTabletStylusIsPressed)
                && !getMovingItem();

        if (rubberMove) {
            QRect bandRect(mMouseDownPos, event->pos());

            bandRect = bandRect.normalized();

            if (!mUBRubberBand) {
                mUBRubberBand = new UBRubberBand(QRubberBand::Rectangle, this);
            }
            mUBRubberBand->setGeometry(bandRect);
            mUBRubberBand->show();

            //          QTime startTime = QTime::currentTime();
            //          QTime testTime = QTime::currentTime();
            QList<QGraphicsItem *> rubberItems = items(bandRect);
            //          qDebug() << "==================";
            //          qDebug() << "| ====rubber items" << testTime.msecsTo(QTime::currentTime());
            //          testTime = QTime::currentTime();
            foreach (QGraphicsItem *item, mJustSelectedItems) {
                if (!rubberItems.contains(item)) {
                    item->setSelected(false);
                    mJustSelectedItems.remove(item);
                }
            }
            //          qDebug() << "| ===foreach length" << testTime.msecsTo(QTime::currentTime());
            //          testTime = QTime::currentTime();

            int counter = 0;
            if (currentTool == UBStylusTool::Selector) {
                foreach (QGraphicsItem *item, items(bandRect)) {

                    if(item->type() == UBGraphicsItemType::PolygonItemType && item->parentItem())
                        item = item->parentItem();

                    if (item->type() == UBGraphicsW3CWidgetItem::Type
                            || item->type() == UBGraphicsPixmapItem::Type
                            || item->type() == UBGraphicsVideoItem::Type
                            || item->type() == UBGraphicsAudioItem::Type
                            || item->type() == UBGraphicsSvgItem::Type
                            || item->type() == UBGraphicsTextItem::Type
                            || item->type() == UBGraphicsStrokesGroup::Type
                            || item->type() == UBGraphicsGroupContainerItem::Type) {


                        if (!mJustSelectedItems.contains(item)) {
                            counter++;
                            item->setSelected(true);
                            mJustSelectedItems.insert(item);
                        }
                    }
                }
            }

            //          qDebug() << "| ==selected items count" << counter << '\n'
            //                   << "| ==selection time" << testTime.msecsTo(QTime::currentTime()) << '\n'
            //                   << "| =elapsed time " << startTime.msecsTo(QTime::currentTime()) << '\n'
            //                   << "==================";
            //          QCoreApplication::removePostedEvents(scene(), 0);
        }
        handleItemMouseMove(event);
    } break;

    case UBStylusTool::Text :
    case UBStylusTool::Capture : {
        if (mRubberBand && (mIsCreatingTextZone || mIsCreatingSceneGrabZone)) {
            mRubberBand->setGeometry(QRect(mMouseDownPos, event->pos()).normalized());
            event->accept();
        }
        else
            QGraphicsView::mouseMoveEvent (event);

    } break;

    default:
        if (!mTabletStylusIsPressed && scene()) {
            const QPointF scenePosition = mapToScene(
                    UBGeometryUtils::pointConstrainedInRect(event->pos(), rect()));
            if (currentTool == UBStylusTool::Line
                    && UBDrawingController::drawingController()->lineGeometryMode()
                       == UBDrawingController::PolygonGeometry)
                scene()->updatePolygonPreview(scenePosition);
            else
                scene()->inputDeviceMove(scenePosition, mMouseButtonIsPressed,
                        event->modifiers());
        }
        event->accept ();
    }

    //  qDebug() << "mouse move time" << mouseMoveTime.msecsTo(QTime::currentTime());
    //  lastCallTime = QTime::currentTime();

}

void UBBoardView::movingItemDestroyed(QObject*)
{
    setMovingItem(nullptr);
}

void UBBoardView::mouseReleaseEvent (QMouseEvent *event)
{
    UBStylusTool::Enum currentTool = (UBStylusTool::Enum)UBDrawingController::drawingController ()->stylusTool ();

    if (event->button() == Qt::MiddleButton && mMiddleButtonPanActive)
    {
        mMiddleButtonPanActive = false;
        setToolCursor(currentTool);
        event->accept();
        return;
    }

    if (currentTool == UBStylusTool::Pointer && (bIsControl || bIsDesktop))
    {
        mMouseButtonIsPressed = false;
        mPendingStylusReleaseEvent = false;
        mTabletStylusIsPressed = false;
        setMovingItem(nullptr);
        mLongPressTimer.stop();
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
        updateLaserPointer(event->position());
#else
        updateLaserPointer(event->localPos());
#endif
        event->accept();
        return;
    }

    const bool polygonTool = currentTool == UBStylusTool::Line
            && UBDrawingController::drawingController()->lineGeometryMode()
               == UBDrawingController::PolygonGeometry;

    // Polygon clicks are discrete vertex operations, not drag operations.
    // Their press handler may rebuild or commit all preview items, so never
    // send either mouse-button release through the generic item cleanup.
    if (polygonTool)
    {
        mMouseButtonIsPressed = false;
        mPendingStylusReleaseEvent = false;
        mTabletStylusIsPressed = false;
        mLongPressTimer.stop();
        event->accept();
        return;
    }

    setToolCursor (currentTool);
    // first/ propagate device release to the scene
    if (scene() && !polygonTool)
        scene()->inputDeviceRelease(currentTool, event->modifiers());

#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
    QPointF eventPosition = event->position();
#else
    QPointF eventPosition = event->localPos();
#endif

    if (mTolerantShapePress && currentTool == UBStylusTool::Selector) {
        if (auto* item = dynamic_cast<UBGraphicsItem*>(getMovingItem()))
            item->Delegate()->commitUndoStep();
        if (getMovingItem() && !mWidgetMoved && isMultipleSelectionEnabled())
            getMovingItem()->setSelected(!getMovingItem()->isSelected());
        mTolerantShapePress = false;
        mWidgetMoved = false;
        mMouseButtonIsPressed = mPendingStylusReleaseEvent = mTabletStylusIsPressed = false;
        setMovingItem(nullptr);
        mLongPressTimer.stop();
        scene()->updateSelectionFrame();
        updateSelectorHover(eventPosition);
        event->accept();
        return;
    }

    if (currentTool == UBStylusTool::Selector)
    {
        if (bIsDesktop) {
            event->ignore();
            return;
        }

        UBGraphicsItem *graphicsItem = dynamic_cast<UBGraphicsItem*>(getMovingItem());
        if (graphicsItem)
            graphicsItem->Delegate()->commitUndoStep();

        bool bReleaseIsNeed = true;
        if (getMovingItem() != determineItemToPress(scene()->itemAt(this->mapToScene(eventPosition.toPoint()), QTransform())))
        {
            setMovingItem(nullptr);
            bReleaseIsNeed = false;
        }
        if (mWidgetMoved)
        {
            auto item = getMovingItem();

            if (item && item->type() == UBGraphicsWidgetItem::Type)
            {
                UBGraphicsWidgetItem* widgetItem = qgraphicsitem_cast<UBGraphicsWidgetItem *>(item);
                widgetItem->updatePosition();
            }

            mWidgetMoved = false;
            setMovingItem(nullptr);
        }
        else
        {
            if (getMovingItem())
            {
                if (!isCppTool(getMovingItem()) || UBGraphicsCurtainItem::Type == getMovingItem()->type())
                {
                    if (suspendedMousePressEvent)
                    {
                        QGraphicsView::mousePressEvent(suspendedMousePressEvent);     // suspendedMousePressEvent is deleted by old Qt event loop
                        setMovingItem(NULL);
                        delete suspendedMousePressEvent;
                        suspendedMousePressEvent = NULL;
                        bReleaseIsNeed = true;
                    }
                    else
                    {
                        if (isUBItem(getMovingItem()) &&
                                DelegateButton::Type != getMovingItem()->type() &&
                                UBGraphicsDelegateFrame::Type !=  getMovingItem()->type() &&
                                UBGraphicsCache::Type != getMovingItem()->type() &&
                                !(!isMultipleSelectionEnabled() && getMovingItem()->parentItem() && UBGraphicsWidgetItem::Type == getMovingItem()->type() && UBGraphicsGroupContainerItem::Type == getMovingItem()->parentItem()->type()))
                        {
                            bReleaseIsNeed = false;
                            if (getMovingItem()->isSelected() && isMultipleSelectionEnabled())
                                getMovingItem()->setSelected(false);
                            else
                                if (getMovingItem()->parentItem() && getMovingItem()->parentItem()->isSelected() && isMultipleSelectionEnabled())
                                    getMovingItem()->parentItem()->setSelected(false);
                                else
                                {
                                    if (getMovingItem()->isSelected())
                                        bReleaseIsNeed = true;

                                    UBGraphicsTextItem* textItem = dynamic_cast<UBGraphicsTextItem*>(getMovingItem());
                                    UBGraphicsMediaItem* movieItem = dynamic_cast<UBGraphicsMediaItem*>(getMovingItem());
                                    if(textItem)
                                        textItem->setSelected(true);
                                    else if(movieItem)
                                        movieItem->setSelected(true);
                                    else
                                        getMovingItem()->setSelected(true);
                                }

                        }
                    }
                }
                else
                    bReleaseIsNeed = true;
            }
            else
                bReleaseIsNeed = true;
        }

        if (bReleaseIsNeed)
        {
            QGraphicsView::mouseReleaseEvent (event);
        }
    }
    else if (currentTool == UBStylusTool::Text)
    {
        bool bReleaseIsNeed = true;
        if (getMovingItem() != determineItemToPress(scene()->itemAt(this->mapToScene(eventPosition.toPoint()), QTransform())))
        {
            setMovingItem(NULL);
            bReleaseIsNeed = false;
        }

        UBGraphicsItem *graphicsItem = dynamic_cast<UBGraphicsItem*>(getMovingItem());
        if (graphicsItem)
            graphicsItem->Delegate()->commitUndoStep();

        if (mWidgetMoved)
        {
            mWidgetMoved = false;
            setMovingItem(NULL);
            if (scene () && mRubberBand && mIsCreatingTextZone) {
                QRect rubberRect = mRubberBand->geometry ();

                UBGraphicsTextItem* textItem = scene()->addTextHtml ("", mapToScene (rubberRect.topLeft ()));
                event->accept ();

                UBDrawingController::drawingController ()->setStylusTool (UBStylusTool::Selector);

                textItem->setTextInteractionFlags(Qt::TextEditorInteraction);
                textItem->setSelected(true);

                UBGraphicsTextItemDelegate * textItemDelegate = dynamic_cast<UBGraphicsTextItemDelegate*>(textItem->Delegate());

                if (textItemDelegate)
                {
                    if (rubberRect.width() == 0)
                    {
                        textItem->setTextWidth(scene()->nominalSize().width() / mController->currentZoom() / 4.);
                    }
                    else if (rubberRect.width() <= (textItemDelegate->titleBarWidth() * mController->currentZoom()))
                    {
                        textItem->setTextWidth(textItemDelegate->titleBarWidth());
                    }
                    else // rubberRect.width() > (textItemDelegate->titleBarWidth() * mController->currentZoom())
                    {
                        textItem->setTextWidth(mapToScene(rubberRect).boundingRect().width());
                    }
                }
                else
                {
                    textItem->setTextWidth(scene()->nominalSize().width() / mController->currentZoom() / 4.);
                }
                textItem->setFocus();
            }
        }
        else if (getMovingItem() && (!isCppTool(getMovingItem()) || UBGraphicsCurtainItem::Type == getMovingItem()->type()))
        {
            if (suspendedMousePressEvent)
            {
                QGraphicsView::mousePressEvent(suspendedMousePressEvent);     // suspendedMousePressEvent is deleted by old Qt event loop
                setMovingItem(NULL);
                delete suspendedMousePressEvent;
                suspendedMousePressEvent = NULL;
                bReleaseIsNeed = true;
            }
            else{
                if (isUBItem(getMovingItem()) &&
                        DelegateButton::Type != getMovingItem()->type() &&
                        QGraphicsSvgItem::Type !=  getMovingItem()->type() &&
                        UBGraphicsDelegateFrame::Type !=  getMovingItem()->type() &&
                        UBGraphicsCache::Type != getMovingItem()->type() &&
                        !(!isMultipleSelectionEnabled() && getMovingItem()->parentItem() && UBGraphicsWidgetItem::Type == getMovingItem()->type() && UBGraphicsGroupContainerItem::Type == getMovingItem()->parentItem()->type()))
                {
                    bReleaseIsNeed = false;
                    if (getMovingItem()->isSelected() && isMultipleSelectionEnabled())
                        getMovingItem()->setSelected(false);
                    else
                        if (getMovingItem()->parentItem() && getMovingItem()->parentItem()->isSelected() && isMultipleSelectionEnabled())
                            getMovingItem()->parentItem()->setSelected(false);
                        else
                        {
                            if (getMovingItem()->isSelected())
                                bReleaseIsNeed = true;

                            getMovingItem()->setSelected(true);
                        }

                }
            }
        }
        else
            bReleaseIsNeed = true;

        if (bReleaseIsNeed)
        {
            QGraphicsView::mouseReleaseEvent (event);
        }
    }
    else if (currentTool == UBStylusTool::Play) {
        if (bIsDesktop) {
            event->ignore();
            return;
        }

        if (mWidgetMoved)
        {
            if (getMovingItem())
            {
                getMovingItem()->setSelected(false);
                setMovingItem(NULL);
            }
            mWidgetMoved = false;
        }
        else {
            if (suspendedMousePressEvent) {
                QGraphicsView::mousePressEvent(suspendedMousePressEvent);     // suspendedMousePressEvent is deleted by old Qt event loop
                setMovingItem(NULL);
                delete suspendedMousePressEvent;
                suspendedMousePressEvent = NULL;
            }
        }
        QGraphicsView::mouseReleaseEvent (event);
    }
    else if (currentTool == UBStylusTool::Capture)
    {

        if (scene () && mRubberBand && mIsCreatingSceneGrabZone && mRubberBand->geometry ().width () > 16)
        {
            QRect rect = mRubberBand->geometry ();
            QPointF sceneTopLeft = mapToScene (rect.topLeft ());
            QPointF sceneBottomRight = mapToScene (rect.bottomRight ());
            QRectF sceneRect (sceneTopLeft, sceneBottomRight);

            mController->grabScene (sceneRect);

            event->accept ();
        }
        else
        {
            QGraphicsView::mouseReleaseEvent (event);
        }

        mIsCreatingSceneGrabZone = false;
    }
    else
    {
        if (mPendingStylusReleaseEvent || mMouseButtonIsPressed)
        {
            event->accept ();
        }
    }


    if (mUBRubberBand) {
        mUBRubberBand->hide();
        delete mUBRubberBand;
        mUBRubberBand = NULL;
    }

    if (mRubberBand) {
        mRubberBand->hide();
        delete mRubberBand;
        mRubberBand = NULL;
    }

    mMouseButtonIsPressed = false;
    mPendingStylusReleaseEvent = false;
    mTabletStylusIsPressed = false;
    mTolerantShapePress = false;
    setMovingItem(NULL);

    mLongPressTimer.stop();
    scene()->updateSelectionFrame();
    if (currentTool == UBStylusTool::Selector)
        updateSelectorHover(eventPosition);
}

bool UBBoardView::hasActiveStroke() const
{
    if (!bIsControl || !(mMouseButtonIsPressed || mTabletStylusIsPressed))
        return false;
    auto *dc = UBDrawingController::drawingController();
    const int tool = dc->stylusTool();
    return tool == UBStylusTool::Pen || tool == UBStylusTool::Marker || tool == UBStylusTool::Eraser
            || (tool == UBStylusTool::Line && dc->lineGeometryMode() != UBDrawingController::PolygonGeometry);
}

bool UBBoardView::finishActiveStroke()
{
    if (!hasActiveStroke())
        return false;
    // Clear view state before the scene emits synchronous undo-stack signals.
    mLongPressTimer.stop();
    mMouseButtonIsPressed = mTabletStylusIsPressed = mPendingStylusReleaseEvent = false;
    setMovingItem(nullptr);
    const auto current = scene();
    return current && current->inputDeviceRelease();
}

void UBBoardView::forcedTabletRelease ()
{
    if (hasActiveStroke()) {
        finishActiveStroke();
        return;
    }
    mTolerantShapePress = false;
    if (mMiddleButtonPanActive)
    {
        mMiddleButtonPanActive = false;
        setToolCursor(UBDrawingController::drawingController()->stylusTool());
    }

    if (mMouseButtonIsPressed || mTabletStylusIsPressed || mPendingStylusReleaseEvent)
    {
        qWarning () << "dirty mouse/tablet state:";
        qWarning () << "mMouseButtonIsPressed =" << mMouseButtonIsPressed;
        qWarning () << "mTabletStylusIsPressed = " << mTabletStylusIsPressed;
        qWarning () << "mPendingStylusReleaseEvent" << mPendingStylusReleaseEvent;
        qWarning () << "forcing device release";

        scene ()->inputDeviceRelease ();

        mMouseButtonIsPressed = false;
        mTabletStylusIsPressed = false;
        mPendingStylusReleaseEvent = false;
    }
}

void UBBoardView::mouseDoubleClickEvent (QMouseEvent *event)
{
    // We don't want a double click, we want two clicks
    mousePressEvent (event);
}

void UBBoardView::wheelEvent (QWheelEvent *wheelEvent)
{
    if (!isInteractive())
    {
        // ignore event on non-interactive views
        wheelEvent->accept();
        return;
    }

    // Zoom in/out when Ctrl is pressed
    if (wheelEvent->modifiers() == Qt::ControlModifier && wheelEvent->angleDelta().x() == 0)
    {
        qreal angle = wheelEvent->angleDelta().y();
        qreal zoomBase = UBSettings::settings()->boardZoomBase->get().toDouble();
        qreal zoomFactor = qPow(zoomBase, angle);
#if (QT_VERSION >= QT_VERSION_CHECK(5, 14, 0))
        mController->zoom(zoomFactor, mapToScene(wheelEvent->position().toPoint()));
#else
        mController->zoom(zoomFactor, mapToScene(wheelEvent->pos()));
#endif
        wheelEvent->accept();
        return;
    }

    QList<QGraphicsItem *> selItemsList = scene()->selectedItems();
    // if items selected, then forward mouse wheel event to item
    if( selItemsList.count() > 0 )
    {
        // only one selected item possible, so we will work with first item only
        QGraphicsItem * selItem = selItemsList[0];

        // get items list under mouse cursor
#if (QT_VERSION >= QT_VERSION_CHECK(5, 14, 0))
        QPointF scenePos = mapToScene(wheelEvent->position().toPoint());
#else
        QPointF scenePos = mapToScene(wheelEvent->pos());
#endif
        QList<QGraphicsItem *> itemsList = scene()->items(scenePos);

        bool isSelectedAndMouseHower = itemsList.contains(selItem);
        if(isSelectedAndMouseHower)
        {
            QTransform previousTransform = viewportTransform();
            QGraphicsView::wheelEvent(wheelEvent);

            if (previousTransform != viewportTransform())
            {
                // processing the event changed the transformation
                UBApplication::applicationController->adjustDisplayView();
            }

            return;
        }
    }

    // event not handled, send it to QAbstractScrollArea to scroll with wheel event
    QAbstractScrollArea::wheelEvent(wheelEvent);

#if (QT_VERSION < QT_VERSION_CHECK(6, 0, 0))
    // workaround: foreground not repainted after scrolling on Qt5 (fixed in Qt6)
    // setForegroundBrush internally invokes the private function uopdateAll() unconditionally
    setForegroundBrush(foregroundBrush());
#endif

    UBApplication::applicationController->adjustDisplayView();
}

void UBBoardView::leaveEvent (QEvent * event)
{
    if (scene ())
        scene ()->leaveEvent (event);

    mJustSelectedItems.clear();

    QGraphicsView::leaveEvent (event);
}

void UBBoardView::drawItems (QPainter *painter, int numItems, QGraphicsItem* items[], const QStyleOptionGraphicsItem options[])
{
    if (!mFilterZIndex)
        QGraphicsView::drawItems (painter, numItems, items, options);
    else
    {
        int count = 0;

        QGraphicsItem** itemsFiltered = new QGraphicsItem*[numItems];
        QStyleOptionGraphicsItem *optionsFiltered = new QStyleOptionGraphicsItem[numItems];

        for (int i = 0; i < numItems; i++)
        {
            if (shouldDisplayItem (items[i]))
            {
                itemsFiltered[count] = items[i];
                optionsFiltered[count] = options[i];
                count++;
            }
        }

        QGraphicsView::drawItems (painter, count, itemsFiltered, optionsFiltered);

        delete[] optionsFiltered;
        delete[] itemsFiltered;
    }
}

void UBBoardView::dragMoveEvent(QDragMoveEvent *event)
{
    QGraphicsView::dragMoveEvent(event);
    event->acceptProposedAction();
}

void UBBoardView::dropEvent (QDropEvent *event)
{
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
    QPointF eventPosition = event->position();
#else
    QPointF eventPosition = event->pos();
#endif
    QGraphicsItem *onItem = itemAt(eventPosition.x(),eventPosition.y());
    if (onItem && onItem->type() == UBGraphicsWidgetItem::Type && onItem->acceptDrops())
    {
        //items like images, sounds, etc.. can be passed to the board or to an application or interactivity. Both actions are acceptable.
        // We should ask the user what he wanted to achieve when object is dropped over a widget.
        if (UBApplication::mainWindow->yesNoQuestion(tr("Is it for Board or Widget ?"),
                                                     tr("Are you trying to drop the object(s) inside the widget ?")))
        {
            QGraphicsView::dropEvent(event);
        }
        else
        {
            if (!event->source()
                        || qobject_cast<UBDocumentThumbnailsView *>(event->source())
                        || qobject_cast<QWebEngineView*>(event->source())
                        || qobject_cast<QListView *>(event->source()))
            {
                    mController->processMimeData (event->mimeData(), mapToScene (eventPosition.toPoint()));
                    event->acceptProposedAction();
            }
        }
    }
    else
    {
        if (!event->source()
                    || qobject_cast<UBDocumentThumbnailsView *>(event->source())
                    || qobject_cast<QWebEngineView*>(event->source())
                    || qobject_cast<QListView *>(event->source()))
        {
                mController->processMimeData (event->mimeData(), mapToScene (eventPosition.toPoint()));
                event->acceptProposedAction();
        }
    }

    //prevent features in UBFeaturesWidget deletion from the model when event is processing inside
    //Qt base classes
    if (event->dropAction() == Qt::MoveAction) {
        event->setDropAction(Qt::CopyAction);
    }

    mMouseButtonIsPressed = false;
    mPendingStylusReleaseEvent = false;
    mTabletStylusIsPressed = false;
    setMovingItem(nullptr);
}

void UBBoardView::resizeEvent (QResizeEvent * event)
{
    // QGraphicsView receives the viewport resize, not the top-level resize.
    // Sample the *old* viewport before Qt recomputes scrollbar ranges.
    const bool control = mController && mController->controlView() == this;
    if (control && event->oldSize().isValid() && !event->oldSize().isEmpty()
            && scene() && scene() == mController->activeScene()) {
        const auto previousCenter = QPointF(event->oldSize().width() / 2.,
                                            event->oldSize().height() / 2.);
        scene()->setViewState(UBGraphicsScene::SceneViewState(
                mController->currentZoom(), 0, 0,
                viewportTransform().inverted().map(previousCenter)));
    }
    QGraphicsView::resizeEvent(event);
    if (!control || !scene()) {
        setSceneRect(-width() * 5., -height() * 5., width() * 10., height() * 10.);
        centerOn(0, 0);
    }

    emit resized (event);
}

void UBBoardView::repaintInk(const QRect &damage)
{
    if (damage.isEmpty() || !isVisible()) return;
    // Keep immediate pen feedback. Batch a second pass over only the trail
    // (not its rectangular hull) so missed intermediate updates can recover
    // without a full-screen refresh on every move or a busy refresh loop.
    if (hasActiveStroke()) {
        mPendingInk |= damage;
        // Debounce, don't sample periodically: an earlier scheduled refresh
        // may itself be lost in the same burst. Keep the damage until the
        // pointer rests. Bound region complexity on very long diagonal paths.
        if (mPendingInk.rectCount() > 96)
            mPendingInk = QRegion(mPendingInk.boundingRect());
        mInkRetry.start(32);
        // A skipped paint may have cleared a larger, coalesced rectangle
        // than we asked for. Retry the active trail on the next input, not
        // just the very last tip. Healthy moves still paint only the tip.
        if (mUnpaintedInk.isEmpty())
            mUnpaintedInk = QRegion(damage);
        else {
            // Adjacent dirty regions can round in opposite directions on
            // a fractional-DPI screen. Repair them in one contiguous pass.
            mUnpaintedInk = QRegion(mUnpaintedInk.boundingRect() | mPendingInk.boundingRect());
        }
        mUnpaintedInk &= viewport()->rect();
        const auto requested = mUnpaintedInk;
        viewport()->repaint(requested);
        return;
    }
    viewport()->repaint(damage);
}

void UBBoardView::paintEvent(QPaintEvent *event)
{
    // The backing store rounds the clipping edge to physical pixels. Include
    // the neighboring stroke segments in the scene lookup even if only their
    // antialiased edges reach that clip. Qt still clips actual painting to
    // the original exposed pixels.
    if (!mPendingInk.isEmpty() && mPendingInk.intersects(event->rect()) && hasActiveStroke()) {
        QPaintEvent lookup(event->rect().adjusted(-3, -3, 3, 3).intersected(viewport()->rect()));
        QGraphicsView::paintEvent(&lookup);
    } else {
        QGraphicsView::paintEvent(event);
    }
    if (!mUnpaintedInk.isEmpty())
        mUnpaintedInk -= event->region();

    // ignore paint events under the left palette
    int paletteWidth = UBApplication::boardController->paletteManager()->leftPalette()->width();

    if (event->rect().right() >= paletteWidth)
    {
        emit painted(mapToScene(event->rect()).boundingRect());
    }
}

void UBBoardView::drawBackground (QPainter *painter, const QRectF &rect)
{
    // draw the background of the QGraphicsScene
    QGraphicsView::drawBackground(painter, rect);

    if (testAttribute (Qt::WA_TranslucentBackground))
    {
        return;
    }

    if (!mFilterZIndex && scene () && !scene()->property("borderlessPage").toBool())
    {
        QSize pageNominalSize = scene ()->nominalSize ();

        if (pageNominalSize.isValid ())
        {
            qreal penWidth = 8.0 / transform ().m11 ();

            QRectF pageRect (pageNominalSize.width () / -2, pageNominalSize.height () / -2
                             , pageNominalSize.width (), pageNominalSize.height ());

            pageRect.adjust (-penWidth / 2, -penWidth / 2, penWidth / 2, penWidth / 2);

            QColor docSizeColor;

            if (scene ()->isDarkBackground ())
                docSizeColor = UBSettings::documentSizeMarkColorDarkBackground;
            else
                docSizeColor = UBSettings::documentSizeMarkColorLightBackground;

            QPen pen (docSizeColor);
            pen.setWidth (penWidth);
            painter->setPen (pen);
            painter->drawRect (pageRect);
        }
    }
}

void UBBoardView::drawForeground(QPainter* painter, const QRectF& rect)
{
    if (scene() && scene()->property("borderlessPage").toBool())
        return;
    QTransform transform{viewportTransform()};
    QRect viewportRect(0, 0, viewport()->width(), viewport()->height());
    QRectF visible{mapToScene(viewportRect).boundingRect()};

    painter->save();
    QColor color{0x808080};
    color.setAlphaF(0.3);
    QBrush brush{color};
    painter->setBrush(brush);
    painter->setPen(Qt::NoPen);

    if (mMargins.left())
    {
        QRectF cover{visible};
        auto leftMargin = mMargins.left() / transform.m11();
        cover.setRight(cover.left() + leftMargin);
        painter->drawRect(cover);
    }

    if (mMargins.right())
    {
        QRectF cover{visible};
        auto rightMargin = mMargins.right() / transform.m11();
        cover.setLeft(cover.right() - rightMargin);
        painter->drawRect(cover);
    }

    if (mMargins.top())
    {
        QRectF cover{visible};
        auto topMargin = mMargins.top() / transform.m22();
        cover.setBottom(cover.top() + topMargin);
        painter->drawRect(cover);
    }

    if (mMargins.bottom())
    {
        QRectF cover{visible};
        auto bottomMargin = mMargins.bottom() / transform.m22();
        cover.setTop(cover.bottom() - bottomMargin);
        painter->drawRect(cover);
    }

    painter->restore();
}

void UBBoardView::scrollContentsBy(int dx, int dy)
{
    QGraphicsView::scrollContentsBy(dx, dy);
    if (scene())
        scene()->controlViewportChanged();
}

void UBBoardView::settingChanged (QVariant newValue)
{
    Q_UNUSED (newValue);

    mPenPressureSensitive = UBSettings::settings ()->boardPenPressureSensitive->get ().toBool ();
    mMarkerPressureSensitive = UBSettings::settings ()->boardMarkerPressureSensitive->get ().toBool ();
    mUseHighResTabletEvent = UBSettings::settings ()->boardUseHighResTabletEvent->get ().toBool ();
}

void UBBoardView::virtualKeyboardActivated(bool b)
{
    UBPlatformUtils::setWindowNonActivableFlag(this, b);
    mVirtualKeyboardActive = b;
    setInteractive(!b);
}


// Apple remote desktop sends funny events when the transmission is bad

bool UBBoardView::isAbsurdPoint(QPoint point)
{
    return QGuiApplication::screenAt(mapToGlobal(point)) == nullptr;
}

void UBBoardView::focusOutEvent (QFocusEvent * event)
{
    Q_UNUSED (event);
    if (bIsControl || bIsDesktop)
        hideLaserPointer();
}

void UBBoardView::setToolCursor (int tool)
{
    mShapeHoverCursorActive = false;
    viewport()->setCursor(UBResources::resources()->cursorForTool(tool));
    if (bIsControl || bIsDesktop)
    {
        if (tool != UBStylusTool::Pointer)
            hideLaserPointer();
    }
}


bool UBBoardView::hasSelectedParents(QGraphicsItem * item)
{
    if (item->isSelected())
        return true;
    if (item->parentItem()==NULL)
        return false;
    return hasSelectedParents(item->parentItem());
}
