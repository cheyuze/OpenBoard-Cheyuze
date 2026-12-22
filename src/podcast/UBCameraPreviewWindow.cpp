/*
 * Copyright (C) 2015-2022 Departement de l'Instruction Publique (DIP-SEM)
 *
 * This file is part of OpenBoard.
 */

#include "UBCameraPreviewWindow.h"

#include <QCamera>
#include <QMediaCaptureSession>
#include <QMediaDevices>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QVideoFrame>
#include <QVideoSink>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {
// Prefer an advertised HD format with enough frames for natural motion. Never
// request 4K just to shrink it for a picture-in-picture overlay. Leave the
// backend default alone for devices that expose no suitable video format.
int cameraFormatScore(const QSize &size, float rate)
{
    if (size.isEmpty() || qMax(size.width(), size.height()) > 1920
            || qMin(size.width(), size.height()) > 1080 || !qIsFinite(rate) || rate < 15)
        return -1;
    const int pixels = size.width() * size.height();
    const int fluidHD = rate >= 23.9f && pixels >= 1280 * 720 ? 3000000 : 0;
    return fluidHD + pixels - qRound(qAbs(30.f - rate) * 100);
}
}

UBCameraPreviewWindow::UBCameraPreviewWindow(QWidget *parent)
    : QWidget(parent, Qt::Tool | Qt::FramelessWindowHint
                       | Qt::WindowStaysOnTopHint
                       | Qt::WindowDoesNotAcceptFocus)
    , mCamera(nullptr)
    , mCaptureSession(nullptr)
    , mVideoSink(nullptr)
    , mDragging(false)
{
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setMouseTracking(true);
    setFocusPolicy(Qt::NoFocus);
    setWindowTitle(QStringLiteral("摄像头预览"));
    setAccessibleName(windowTitle());
    setToolTip(QStringLiteral("拖动画面移动，拖动边角缩放。也可在录制设置 › 摄像头中选择大小。"));
    resize(240, 135);
}

UBCameraPreviewWindow::~UBCameraPreviewWindow()
{
    stopCamera();
}

bool UBCameraPreviewWindow::startCamera()
{
    if (mCamera)
    {
        show();
        ensureSystemTopMost();
        return true;
    }

    const QList<QCameraDevice> cameras = QMediaDevices::videoInputs();
    if (cameras.isEmpty())
    {
        emit cameraUnavailable(QStringLiteral("没有检测到可用的摄像头。"));
        return false;
    }

    QCameraDevice device;
    if (!mCameraDeviceName.isEmpty())
    {
        for (const QCameraDevice &candidate : cameras)
        {
            if (candidate.description() == mCameraDeviceName)
            {
                device = candidate;
                break;
            }
        }
    }
    if (device.isNull())
        device = QMediaDevices::defaultVideoInput();
    if (device.isNull())
        device = cameras.first();

    mCaptureSession = new QMediaCaptureSession(this);
    mVideoSink = new QVideoSink(this);
    mCamera = new QCamera(device, this);
    int bestScore = -1;
    QCameraFormat preferred;
    for (const auto &format : device.videoFormats()) {
        const int score = cameraFormatScore(format.resolution(), format.maxFrameRate());
        if (score > bestScore) {
            preferred = format;
            bestScore = score;
        }
    }
    if (!preferred.isNull())
        mCamera->setCameraFormat(preferred);

    mCaptureSession->setCamera(mCamera);
    mCaptureSession->setVideoSink(mVideoSink);

    connect(mVideoSink, &QVideoSink::videoFrameChanged,
            this, &UBCameraPreviewWindow::videoFrameChanged);
    connect(mCamera, &QCamera::errorOccurred,
            this, &UBCameraPreviewWindow::cameraErrorOccurred,
            Qt::QueuedConnection);

    mCurrentFrame = QImage();
    show();
    ensureSystemTopMost();
    mCamera->start();
    update();
    return true;
}

void UBCameraPreviewWindow::stopCamera()
{
    hide();
    clearCameraObjects();
    mDragging = false;
    mResizeEdges = Qt::Edges();
    unsetCursor();
    mCurrentFrame = QImage();
    update();
}

void UBCameraPreviewWindow::setCameraDeviceName(const QString &deviceName)
{
    if (mCameraDeviceName == deviceName)
        return;

    const bool restart = mCamera != nullptr;
    if (restart)
        stopCamera();
    mCameraDeviceName = deviceName;
    if (restart)
        startCamera();
}

QString UBCameraPreviewWindow::cameraDeviceName() const
{
    return mCameraDeviceName;
}

bool UBCameraPreviewWindow::isCameraActive() const
{
    return mCamera && mCamera->isActive();
}

bool UBCameraPreviewWindow::hasFrame() const
{
    return !mCurrentFrame.isNull();
}

void UBCameraPreviewWindow::setInteractionBounds(const QRect &bounds)
{
    if (bounds.isEmpty() || mInteractionBounds == bounds)
        return;
    mInteractionBounds = bounds;
    applyLayout();
}

void UBCameraPreviewWindow::setWidthPercent(int percent)
{
    mWidthPercent = qBound(8, percent, 65);
    applyLayout();
}

QSize UBCameraPreviewWindow::fittedSize(int requestedWidth) const
{
    // Preserve the actual camera aspect ratio (including 4:3 cameras).
    const QSize source = mCurrentFrame.isNull() ? QSize(16, 9) : mCurrentFrame.size();
    const qreal ratio = qreal(source.width()) / source.height();
    const int limit = mInteractionBounds.isEmpty() ? 1920 : qMax(1, qMin(
            qRound(mInteractionBounds.width() * .65),
            qFloor(mInteractionBounds.height() * .85 * ratio)));
    // A fixed pixel minimum would make every preset the same on a small
    // selection. Keep the 8% drag limit on large displays, too.
    const int minimum = qMax(48, qRound(mInteractionBounds.width() * .08));
    const int width = qBound(qMin(minimum, limit), requestedWidth, limit);
    return QSize(width, qMax(1, qRound(width / ratio)));
}

QRect UBCameraPreviewWindow::insideBounds(QRect rect) const
{
    if (!mInteractionBounds.isEmpty()) {
        const QRect &area = mInteractionBounds;
        rect.moveLeft(qBound(area.left(), rect.left(), qMax(area.left(), area.right() + 1 - rect.width())));
        rect.moveTop(qBound(area.top(), rect.top(), qMax(area.top(), area.bottom() + 1 - rect.height())));
    }
    return rect;
}

void UBCameraPreviewWindow::applyLayout()
{
    if (mInteractionBounds.isEmpty() || mDragging)
        return;
    const auto &area = mInteractionBounds;
    const QSize size = fittedSize(qRound(area.width() * mWidthPercent / 100.));
    const int dx = area.width() - size.width(), dy = area.height() - size.height();
    const int margin = qBound(12, area.width() / 80, 28);
    const QPoint offset = mRelativePosition.x() < 0
            ? QPoint(dx - margin, margin)
            : QPoint(qRound(mRelativePosition.x() * dx), qRound(mRelativePosition.y() * dy));
    setGeometry(insideBounds(QRect(area.topLeft() + offset, size)));
}

void UBCameraPreviewWindow::videoFrameChanged(const QVideoFrame &frame)
{
    // A queued frame can still arrive after disconnecting or replacing a sink.
    // It must never restore the old camera image after stop/device switching.
    if (!mVideoSink || sender() != mVideoSink || !frame.isValid())
        return;

    QImage image = frame.toImage();
    if (image.isNull())
        return;

    const bool sizeChanged = image.size() != mCurrentFrame.size();
    mCurrentFrame = image;
    if (sizeChanged)
        applyLayout();
    update();
}

void UBCameraPreviewWindow::cameraErrorOccurred()
{
    if (!mCamera || sender() != mCamera)
        return;

    const QString message = mCamera && !mCamera->errorString().isEmpty()
            ? QStringLiteral("摄像头无法启动：%1").arg(mCamera->errorString())
            : QStringLiteral("摄像头无法启动，请检查系统权限或是否被其他应用占用。");
    stopCamera();
    emit cameraUnavailable(message);
}

void UBCameraPreviewWindow::paintFrame(QPainter &painter, const QRectF &target) const
{
    if (target.isEmpty())
        return;
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    const QRectF outer = target.adjusted(1.5, 1.5, -1.5, -1.5);
    constexpr qreal radius = 14;
    QPainterPath clip;
    clip.addRoundedRect(outer, radius, radius);
    painter.save();
    painter.setClipPath(clip, Qt::IntersectClip);
    if (!mCurrentFrame.isNull()) {
        // Mirror while drawing instead of copying a full HD image per frame.
        painter.translate(target.left() + target.right(), 0);
        painter.scale(-1, 1);
        painter.drawImage(target, mCurrentFrame);
    } else {
        painter.fillRect(outer, QColor(15, 23, 42, 242));
        painter.setPen(QColor(226, 232, 240));
        painter.drawText(outer, Qt::AlignCenter, QStringLiteral("摄像头启动中…"));
    }
    painter.restore();
    painter.setPen(QPen(QColor(255, 255, 255, 190), 2.0));
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(outer, radius, radius);
    painter.restore();
}

void UBCameraPreviewWindow::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    paintFrame(painter, rect());
    painter.setRenderHint(QPainter::Antialiasing);
    if (hasFrame()) {
        painter.setPen(QPen(Qt::white, 1.5));
        painter.setBrush(QColor(22, 163, 74));
        painter.drawEllipse(QPointF(15, 15), 4.5, 4.5);
    }

    // Keep the two lower grips easy to find against dark or light footage.
    const qreal scale = qMin(1., qMin(width() / 82., height() / 64.));
    for (bool right : {false, true}) {
        painter.save();
        painter.translate(right ? width() : 0, height());
        painter.scale(right ? -scale : scale, scale);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(15, 23, 42, 172));
        painter.drawRoundedRect(QRectF(6, -28, 22, 22), 8, 8);
        painter.setPen(QPen(Qt::white, 1.8, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(12, -21, 21, -12);
        painter.drawLine(12, -16, 16, -12);
        painter.restore();
    }
}

void UBCameraPreviewWindow::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    ensureSystemTopMost();
}

void UBCameraPreviewWindow::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton)
    {
        QWidget::mousePressEvent(event);
        return;
    }

    mDragging = true;
    mResizeEdges = resizeEdgesAt(event->position().toPoint());
    mDragStartGeometry = geometry();
    mDragStartGlobalPosition = event->globalPosition().toPoint();
    if (mResizeEdges == Qt::Edges())
        setCursor(Qt::ClosedHandCursor);
    event->accept();
}

void UBCameraPreviewWindow::mouseMoveEvent(QMouseEvent *event)
{
    if (!mDragging)
    {
        updateInteractionCursor(event->position().toPoint());
        QWidget::mouseMoveEvent(event);
        return;
    }

    const QPoint delta = event->globalPosition().toPoint()
            - mDragStartGlobalPosition;
    QRect adjusted = mDragStartGeometry;

    if (mResizeEdges == Qt::Edges())
    {
        adjusted.translate(delta);
    }
    else
    {
        const bool left = mResizeEdges.testFlag(Qt::LeftEdge);
        const bool top = mResizeEdges.testFlag(Qt::TopEdge);
        const int dx = left ? -delta.x() : delta.x();
        const int dy = top ? -delta.y() : delta.y();
        const bool horizontal = left || mResizeEdges.testFlag(Qt::RightEdge);
        const bool vertical = top || mResizeEdges.testFlag(Qt::BottomEdge);
        const qreal ratio = qreal(adjusted.width()) / qMax(1, adjusted.height());
        const int change = !vertical || (horizontal && qAbs(dx) >= qAbs(dy))
                ? dx : qRound(dy * ratio);
        const QSize size = fittedSize(adjusted.width() + change);
        const auto anchor = adjusted;
        adjusted.setSize(size);
        if (left) adjusted.moveRight(anchor.right());
        if (top) adjusted.moveBottom(anchor.bottom());
        if (!horizontal) adjusted.moveCenter(QPoint(anchor.center().x(), adjusted.center().y()));
        if (!vertical) adjusted.moveCenter(QPoint(adjusted.center().x(), anchor.center().y()));
    }
    setGeometry(insideBounds(adjusted));
    event->accept();
}

void UBCameraPreviewWindow::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && mDragging)
    {
        mDragging = false;
        if (!mInteractionBounds.isEmpty() && geometry() != mDragStartGeometry) {
            const auto offset = pos() - mInteractionBounds.topLeft();
            mRelativePosition = QPointF(qreal(offset.x()) / qMax(1, mInteractionBounds.width() - width()),
                    qreal(offset.y()) / qMax(1, mInteractionBounds.height() - height()));
            if (mResizeEdges != Qt::Edges()) {
                mWidthPercent = qBound(8, qRound(100. * width() / mInteractionBounds.width()), 65);
                emit widthPercentChanged(mWidthPercent);
            }
        }
        mResizeEdges = Qt::Edges();
        updateInteractionCursor(event->position().toPoint());
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void UBCameraPreviewWindow::leaveEvent(QEvent *event)
{
    if (!mDragging)
        unsetCursor();
    QWidget::leaveEvent(event);
}

Qt::Edges UBCameraPreviewWindow::resizeEdgesAt(const QPoint &position) const
{
    const int corner = qMin(30, qMin(width(), height()) / 3);
    const bool inCorner = (position.x() < corner || position.x() >= width() - corner)
            && (position.y() < corner || position.y() >= height() - corner);
    const int edgeWidth = inCorner ? corner : qMin(9, corner / 2);
    Qt::Edges edges;
    if (position.x() <= edgeWidth)
        edges |= Qt::LeftEdge;
    else if (position.x() >= width() - edgeWidth - 1)
        edges |= Qt::RightEdge;

    if (position.y() <= edgeWidth)
        edges |= Qt::TopEdge;
    else if (position.y() >= height() - edgeWidth - 1)
        edges |= Qt::BottomEdge;
    return edges;
}

void UBCameraPreviewWindow::updateInteractionCursor(const QPoint &position)
{
    const Qt::Edges edges = resizeEdgesAt(position);
    const bool horizontal = edges.testFlag(Qt::LeftEdge)
            || edges.testFlag(Qt::RightEdge);
    const bool vertical = edges.testFlag(Qt::TopEdge)
            || edges.testFlag(Qt::BottomEdge);

    if (horizontal && vertical)
    {
        const bool forwardDiagonal = (edges.testFlag(Qt::LeftEdge)
                && edges.testFlag(Qt::TopEdge))
                || (edges.testFlag(Qt::RightEdge)
                && edges.testFlag(Qt::BottomEdge));
        setCursor(forwardDiagonal ? Qt::SizeBDiagCursor : Qt::SizeFDiagCursor);
    }
    else if (horizontal)
        setCursor(Qt::SizeHorCursor);
    else if (vertical)
        setCursor(Qt::SizeVerCursor);
    else
        setCursor(Qt::OpenHandCursor);
}

void UBCameraPreviewWindow::ensureSystemTopMost()
{
    if (isVisible())
        raise();

#ifdef Q_OS_WIN
    if (winId())
    {
        SetWindowPos(reinterpret_cast<HWND>(winId()), HWND_TOPMOST,
                0, 0, 0, 0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);

        // The preview is composited into the encoder frame explicitly.  Keep
        // the native overlay out of Windows screen grabs to avoid capturing it
        // twice.  Older Windows versions simply ignore this affinity value.
#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif
        SetWindowDisplayAffinity(reinterpret_cast<HWND>(winId()),
                WDA_EXCLUDEFROMCAPTURE);
    }
#endif
}

void UBCameraPreviewWindow::clearCameraObjects()
{
    // Stop can itself cause backend signals. Disconnect first, and process
    // camera errors on a queued connection so cleanup never deletes a camera
    // while its error-emission stack is still running.
    if (mVideoSink)
        disconnect(mVideoSink, nullptr, this, nullptr);
    if (mCamera)
        disconnect(mCamera, nullptr, this, nullptr);

    if (mCamera)
        mCamera->stop();

    if (mCaptureSession)
    {
        mCaptureSession->setVideoSink(nullptr);
        mCaptureSession->setCamera(nullptr);
    }

    delete mCamera;
    mCamera = nullptr;
    delete mVideoSink;
    mVideoSink = nullptr;
    delete mCaptureSession;
    mCaptureSession = nullptr;
}
