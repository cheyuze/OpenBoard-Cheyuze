// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QImage>
#include <QPointer>
#include <QTimer>
#include <QWidget>

class QAction;
class UBBoardController;
class UBGraphicsScene;
class QToolButton;

// A presenter-side widget, never an item in the saved or recorded scene.
class UBBoardOverview final : public QWidget
{
    Q_OBJECT

public:
    UBBoardOverview(UBBoardController *board, QAction *fitAll);
    QRectF viewportBox() const;
    QTransform sceneToMap() const;

signals:
    void centerRequested(const QPointF &point);

protected:
    bool event(QEvent *event) override;
    bool eventFilter(QObject *object, QEvent *event) override;
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;

private:
    void bindScene();
    void refreshVisibility();
    void arrange();
    void scheduleLayout();
    void scheduleThumbnail();
    void refreshThumbnail();
    void endDrag();
    void navigate(const QPointF &point);
    QRectF mapArea() const;
    QRectF visibleScene() const;
    void setCollapsed(bool collapsed);

    QPointer<UBBoardController> mBoard;
    QPointer<UBGraphicsScene> mScene;
    QPointer<QWidget> mStrip;
    QPointer<QWidget> mCamera;
    QToolButton *mFitAll;
    QToolButton *mCollapse;
    QMetaObject::Connection mChanges;
    QTimer mRefresh;
    QImage mThumbnail;
    QRectF mContent;
    bool mCollapsed = false;
    bool mPendingLayout = false;
    bool mPressed = false;
    bool mDragging = false;
    bool mGrabbedViewport = false;
    QPointF mPress;
    QPointF mStartCenter;
    QTransform mDragMapping;
};
