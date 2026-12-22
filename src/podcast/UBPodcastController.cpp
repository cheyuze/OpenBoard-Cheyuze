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




#include "UBPodcastController.h"

#include "frameworks/UBFileSystemUtils.h"
#include "frameworks/UBStringUtils.h"
#include "frameworks/UBPlatformUtils.h"

#include "core/UBApplication.h"
#include "core/UBSettings.h"
#include "core/UBSetting.h"
#include "core/UBDisplayManager.h"
#include "desktop/UBCustomCaptureWindow.h"
#include "desktop/UBDesktopAnnotationController.h"

#include "board/UBBoardController.h"
#include "board/UBBoardView.h"
#include "board/UBBoardPaletteManager.h"
#include "board/UBDrawingController.h"

#include "gui/UBMainWindow.h"
#include "gui/UBUiTheme.h"

#include "web/UBWebController.h"
#include "web/simplebrowser/webview.h"

#include "domain/UBGraphicsScene.h"

#include "UBAbstractVideoEncoder.h"

#include "UBPodcastRecordingPalette.h"
#include "UBCameraPreviewWindow.h"
#include "UBCleanScreenRecording.h"
#include "UBRecordingDeviceSelection.h"

#include <QFileDialog>
#include <QAbstractButton>
#include <QAudioDevice>
#include <QCameraDevice>
#include <QInputDialog>
#include <QMediaDevices>
#include <QMessageBox>
#include <QSaveFile>
#include <QScopedValueRollback>
#include <QStandardPaths>
#include <QTimer>
#include <QDialogButtonBox>
#include <QLabel>
#include <QVBoxLayout>
#include <QPushButton>
#include <QMouseEvent>
#include <QElapsedTimer>
#include <algorithm>
#include <future>
#include <functional>
#include <thread>
#include <string>




#ifdef Q_OS_WIN
    #include <windows.h>
    #include <dwmapi.h>
    #include "ffmpeg/UBFFmpegVideoEncoder.h"
    #include "ffmpeg/UBWindowsAudioInput.h"
    #include "windowsmedia/UBWaveRecorder.h"
#elif defined(Q_OS_OSX)
    #include "ffmpeg/UBFFmpegVideoEncoder.h"
    #include "ffmpeg/UBMicrophoneInput.h"
#elif defined(Q_OS_LINUX)
    #include "ffmpeg/UBFFmpegVideoEncoder.h"
    #include "ffmpeg/UBMicrophoneInput.h"
#endif

#include "core/memcheck.h"

namespace
{
    // A click-through ring outside the captured rectangle. Its center has no
    // native window pixels at all, so the hint never gets baked into an area
    // recording, including on systems without capture-exclusion support.
    class RecordingAreaIndicator final : public QWidget
    {
    public:
        RecordingAreaIndicator()
            : QWidget(nullptr, Qt::Tool | Qt::FramelessWindowHint
                    | Qt::WindowStaysOnTopHint | Qt::WindowTransparentForInput
                    | Qt::WindowDoesNotAcceptFocus)
        {
            setObjectName(QStringLiteral("recordingAreaIndicator"));
            setWindowTitle(QStringLiteral("选区录制范围"));
            setAttribute(Qt::WA_TranslucentBackground);
            setAttribute(Qt::WA_TransparentForMouseEvents);
            setAttribute(Qt::WA_ShowWithoutActivating);
            setFocusPolicy(Qt::NoFocus);
        }

        void setCaptureRect(const QRect &area)
        {
            mAreaSize = area.size();
            setGeometry(area.adjusted(-margin, -margin, margin, margin));
            const QRegion ring = QRegion(rect()).subtracted(
                    QRegion(QRect(QPoint(margin, margin), mAreaSize)));
            setMask(ring);
            update();
        }

    protected:
        void showEvent(QShowEvent *event) override
        {
            QWidget::showEvent(event);
#ifdef Q_OS_WIN
            // Defense in depth; the outside-only mask is also used when this
            // optional OS exclusion is unavailable. Never change capture state.
            if (QGuiApplication::platformName() == QStringLiteral("windows"))
                SetWindowDisplayAffinity(reinterpret_cast<HWND>(winId()), 0x11);
#endif
        }

        void paintEvent(QPaintEvent *) override
        {
            QPainter painter(this);
            painter.setClipRegion(mask());
            painter.setRenderHint(QPainter::Antialiasing);
            const QRectF outline(margin - 1.5, margin - 1.5,
                    mAreaSize.width() + 3.0, mAreaSize.height() + 3.0);
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(Qt::white, 3.0));
            painter.drawRect(outline);
            QPen dash(UBUiTheme::blue(), 1.5, Qt::DashLine);
            dash.setDashPattern({5.0, 4.0});
            painter.setPen(dash);
            painter.drawRect(outline);
        }

    private:
        static constexpr int margin = 4;
        QSize mAreaSize;
    };

    QString recordingWorkingDirectory()
    {
        QString temporaryRoot = QStandardPaths::writableLocation(
                QStandardPaths::TempLocation);
        if (temporaryRoot.isEmpty())
            temporaryRoot = QDir::tempPath();

        QDir temporaryDirectory(temporaryRoot);
        const QString recordingDirectory = QStringLiteral("OpenBoard/Recordings");
        if (temporaryDirectory.mkpath(recordingDirectory))
            return temporaryDirectory.filePath(recordingDirectory);

        // The system temporary directory should normally be writable.  Keep a
        // non-desktop fallback so an unusual TEMP configuration never exposes
        // the in-progress MP4 beside the user's finished lesson videos.
        const QString applicationData = QStandardPaths::writableLocation(
                QStandardPaths::AppLocalDataLocation);
        QDir applicationDataDirectory(applicationData);
        if (!applicationData.isEmpty()
                && applicationDataDirectory.mkpath(QStringLiteral("Recordings")))
        {
            return applicationDataDirectory.filePath(QStringLiteral("Recordings"));
        }

        return temporaryRoot;
    }

    int execCenteredDialog(QDialog *dialog)
    {
        if (!dialog)
            return QDialog::Rejected;

        // Wait until Qt has created and laid out the top-level window.  Moving
        // it before show() is unreliable because its final frame size is not
        // known yet, especially with Windows display scaling enabled.
        QTimer::singleShot(0, dialog, [dialog]() {
            QScreen *screen = dialog->screen();
            if (!screen)
                screen = QGuiApplication::primaryScreen();
            if (!screen)
                return;

            QRect dialogGeometry = dialog->frameGeometry();
            dialogGeometry.moveCenter(screen->availableGeometry().center());
            dialog->move(dialogGeometry.topLeft());
        });

        return dialog->exec();
    }

    void restoreDesktopPointerAfterRecording(bool desktopMode)
    {
        if (!desktopMode || !UBApplication::mainWindow)
            return;

        auto *drawingController = UBDrawingController::drawingController();
        if (!drawingController->isInDesktopMode())
            return;

        // Use the actual selector tool, not just an arrow-shaped cursor. This
        // also makes the desktop drawing background transparent to input and
        // closes the pen/eraser property palettes without clearing any ink.
        QAction *selector = UBApplication::mainWindow->actionSelector;
        if (selector && selector->isEnabled())
            selector->trigger();
        else
            drawingController->setStylusTool(UBStylusTool::Selector);
    }

#ifdef Q_OS_WIN
    struct CaptureWindowInfo
    {
        HWND handle = nullptr;
        QString title;
        QRect geometry;
    };

    bool captureWindowRect(HWND window, RECT &rect, DWORD *pid = nullptr)
    {
        if (!IsWindowVisible(window) || IsIconic(window)
                || GetAncestor(window, GA_ROOT) != window)
            return false;
        const LONG_PTR extendedStyle = GetWindowLongPtrW(window, GWL_EXSTYLE);
        DWORD processId = 0;
        GetWindowThreadProcessId(window, &processId);
        if (!processId || processId == GetCurrentProcessId()
                || (extendedStyle & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)))
            return false;
        DWORD cloaked = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) && cloaked)
            return false;
        wchar_t windowClass[64] = {};
        GetClassNameW(window, windowClass, 64);
        const QString cls = QString::fromWCharArray(windowClass);
        if (cls == "Progman" || cls == "WorkerW" || cls == "Shell_TrayWnd" || cls == "Shell_SecondaryTrayWnd")
            return false;
        if (pid)
            *pid = processId;
        return GetWindowRect(window, &rect) && rect.right - rect.left >= 160 && rect.bottom - rect.top >= 90;
    }

    QString captureWindowTitle(HWND window)
    {
        const int titleLength = GetWindowTextLengthW(window);
        if (titleLength > 0)
        {
            std::wstring titleBuffer(static_cast<size_t>(titleLength + 1), L'\0');
            GetWindowTextW(window, titleBuffer.data(), titleLength + 1);
            const QString title = QString::fromWCharArray(titleBuffer.c_str()).trimmed();
            if (!title.isEmpty())
                return title;
        }
        DWORD pid = 0;
        GetWindowThreadProcessId(window, &pid);
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (process)
        {
            wchar_t path[1024] = {};
            DWORD length = 1024;
            const bool found = QueryFullProcessImageNameW(process, 0, path, &length);
            CloseHandle(process);
            if (found)
                return QFileInfo(QString::fromWCharArray(path, length)).completeBaseName();
        }
        return QStringLiteral("未命名应用窗口");
    }

    BOOL CALLBACK collectCaptureWindows(HWND window, LPARAM data)
    {
        RECT nativeRect = {};
        if (!captureWindowRect(window, nativeRect))
            return TRUE;
        const QRect geometry(nativeRect.left, nativeRect.top,
                nativeRect.right - nativeRect.left,
                nativeRect.bottom - nativeRect.top);
        reinterpret_cast<QList<CaptureWindowInfo>*>(data)->append({window, captureWindowTitle(window), geometry});
        return TRUE;
    }

    QList<CaptureWindowInfo> availableCaptureWindows()
    {
        QList<CaptureWindowInfo> windows;
        EnumWindows(collectCaptureWindows, reinterpret_cast<LPARAM>(&windows));
        std::sort(windows.begin(), windows.end(),
                [](const CaptureWindowInfo& left, const CaptureWindowInfo& right) {
                    return left.title.localeAwareCompare(right.title) < 0;
                });
        return windows;
    }

    QScreen *qtScreenForNativeWindow(HWND window, MONITORINFOEXW *monitorInfo = nullptr)
    {
        MONITORINFOEXW info = {};
        info.cbSize = sizeof(info);
        const HMONITOR monitor = MonitorFromWindow(window,
                MONITOR_DEFAULTTONEAREST);
        if (!monitor || !GetMonitorInfoW(monitor, &info))
            return QGuiApplication::primaryScreen();

        if (monitorInfo)
            *monitorInfo = info;

        const QString deviceName = QString::fromWCharArray(info.szDevice);
        foreach (QScreen *screen, QGuiApplication::screens())
        {
            if (screen->name().compare(deviceName, Qt::CaseInsensitive) == 0)
                return screen;
        }
        return QGuiApplication::primaryScreen();
    }

    QRect nativeWindowGeometry(quintptr windowId)
    {
        HWND window = reinterpret_cast<HWND>(windowId);
        RECT nativeRect = {};
        if (!window || !IsWindow(window) || !GetWindowRect(window, &nativeRect))
            return QRect();

        MONITORINFOEXW monitorInfo = {};
        QScreen *screen = qtScreenForNativeWindow(window, &monitorInfo);
        if (!screen)
            return QRect();

        const qreal scale = screen->devicePixelRatio() > 0.0
                ? screen->devicePixelRatio() : 1.0;
        const QRect logicalScreen = screen->geometry();
        return QRect(
                logicalScreen.left()
                    + qRound((nativeRect.left - monitorInfo.rcMonitor.left) / scale),
                logicalScreen.top()
                    + qRound((nativeRect.top - monitorInfo.rcMonitor.top) / scale),
                qRound((nativeRect.right - nativeRect.left) / scale),
                qRound((nativeRect.bottom - nativeRect.top) / scale));
    }

    QImage captureNativeWindowImage(HWND window)
    {
        RECT nativeRect = {};
        if (!window || !IsWindow(window) || IsIconic(window)
                || !GetWindowRect(window, &nativeRect))
            return {};

        const int width = nativeRect.right - nativeRect.left;
        const int height = nativeRect.bottom - nativeRect.top;
        if (width <= 0 || height <= 0 || qint64(width) * height > 48000000)
            return {};

        HDC screenDc = GetDC(nullptr);
        HDC memoryDc = screenDc ? CreateCompatibleDC(screenDc) : nullptr;
        BITMAPINFO bitmapInfo = {};
        bitmapInfo.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bitmapInfo.bmiHeader.biWidth = width;
        bitmapInfo.bmiHeader.biHeight = -height;
        bitmapInfo.bmiHeader.biPlanes = 1;
        bitmapInfo.bmiHeader.biBitCount = 32;
        bitmapInfo.bmiHeader.biCompression = BI_RGB;
        void *storage = nullptr;
        HBITMAP bitmap = memoryDc ? CreateDIBSection(screenDc, &bitmapInfo,
                DIB_RGB_COLORS, &storage, nullptr, 0) : nullptr;
        if (!screenDc || !memoryDc || !bitmap || !storage)
        {
            if (bitmap)
                DeleteObject(bitmap);
            if (memoryDc)
                DeleteDC(memoryDc);
            if (screenDc)
                ReleaseDC(nullptr, screenDc);
            return {};
        }

        // A DPI-virtualized target may render only its logical surface at
        // (0,0) into this physical-size bitmap. Mark unwritten pixels so we
        // can tell them apart from genuine black content and margins.
        constexpr QRgb rgbMask = 0x00ffffff;
        const auto marker = [](int row) -> QRgb {
            return row % 2 ? 0x00d913ad : 0x0036c5e7;
        };
        auto *pixels = static_cast<QRgb *>(storage);
        for (int y = 0; y < height; ++y)
            std::fill_n(pixels + qsizetype(y) * width, width, marker(y));
        HGDIOBJ previousBitmap = SelectObject(memoryDc, bitmap);
#ifndef PW_RENDERFULLCONTENT
#define PW_RENDERFULLCONTENT 0x00000002
#endif
        const BOOL printed = previousBitmap && previousBitmap != HGDI_ERROR
                && PrintWindow(window, memoryDc, PW_RENDERFULLCONTENT);
        GdiFlush();
        if (previousBitmap && previousBitmap != HGDI_ERROR)
            SelectObject(memoryDc, previousBitmap);

        QImage image;
        if (printed)
        {
            QSize paintedSize(width, height);
            const bool hasUnpaintedCorner =
                    (pixels[qsizetype(height) * width - 1] & rgbMask) == marker(height - 1)
                    && (height == 1 || (pixels[qsizetype(height - 1) * width - 1] & rgbMask) == marker(height - 2));
            if (hasUnpaintedCorner)
            {
                int right = -1;
                int bottom = -1;
                for (int y = 0; y < height; ++y)
                {
                    const QRgb *row = pixels + qsizetype(y) * width;
                    for (int x = width - 1; x >= 0; --x)
                    {
                        if ((row[x] & rgbMask) == marker(y))
                            continue;
                        right = qMax(right, x);
                        bottom = y;
                        break;
                    }
                }
                const QSize footprint(right + 1, bottom + 1);
                const double horizontal = double(footprint.width()) / width;
                const double vertical = double(footprint.height()) / height;
                if (footprint.isEmpty())
                    paintedSize = QSize();
                else if (footprint.width() >= 64 && footprint.height() >= 48
                        && horizontal < .97 && vertical < .97
                        && qAbs(horizontal - vertical) < .025
                        && (pixels[0] & rgbMask) != marker(0)
                        && (pixels[qsizetype(bottom) * width + right] & rgbMask) != marker(bottom))
                    paintedSize = footprint;
            }
            image = QImage(paintedSize, QImage::Format_RGB32);
            for (int y = 0; !image.isNull() && y < image.height(); ++y)
            {
                const QRgb *src = pixels + qsizetype(y) * width;
                auto *dst = reinterpret_cast<QRgb *>(image.scanLine(y));
                for (int x = 0; x < image.width(); ++x)
                    dst[x] = hasUnpaintedCorner && (src[x] & rgbMask) == marker(y)
                            ? 0xff000000 : src[x] | 0xff000000;
            }
            if (!image.isNull() && image.size() != QSize(width, height))
                image = image.scaled(width, height, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        }

        DeleteObject(bitmap);
        DeleteDC(memoryDc);
        ReleaseDC(nullptr, screenDc);
        return image;
    }

    QPixmap captureNativeWindow(HWND window)
    {
        return QPixmap::fromImage(captureNativeWindowImage(window));
    }

    struct WindowHit
    {
        POINT point = {};
        RECT rect = {};
        HWND window = nullptr;
    };

    BOOL CALLBACK hitCaptureWindow(HWND window, LPARAM data)
    {
        auto &hit = *reinterpret_cast<WindowHit*>(data);
        RECT rect = {};
        if (captureWindowRect(window, rect) && PtInRect(&rect, hit.point))
        {
            hit.window = window;
            hit.rect = rect;
            return FALSE;
        }
        return TRUE;
    }

    WindowHit captureWindowAt(POINT point)
    {
        WindowHit hit;
        hit.point = point;
        EnumWindows(hitCaptureWindow, reinterpret_cast<LPARAM>(&hit));
        return hit;
    }

    // A nearly-clear input surface on each monitor consumes the selection
    // click. Its native bounds keep outlines aligned on mixed-DPI screens.
    class WindowPickOverlay final : public QWidget
    {
    public:
        WindowPickOverlay(QDialog *owner, QScreen *screen)
            : QWidget(owner, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint
                      | Qt::WindowDoesNotAcceptFocus)
        {
            setObjectName(QStringLiteral("windowPickOverlay"));
            setAttribute(Qt::WA_TranslucentBackground);
            setAttribute(Qt::WA_ShowWithoutActivating);
            setCursor(Qt::CrossCursor);
            winId();
            windowHandle()->setScreen(screen);
            setGeometry(screen->geometry());
        }

        void outline(const WindowHit &hit)
        {
            QRectF next;
            RECT bounds = {};
            if (hit.window && GetWindowRect(reinterpret_cast<HWND>(winId()), &bounds)
                    && bounds.right > bounds.left && bounds.bottom > bounds.top)
            {
                const qreal sx = qreal(width()) / (bounds.right - bounds.left);
                const qreal sy = qreal(height()) / (bounds.bottom - bounds.top);
                next = QRectF((hit.rect.left - bounds.left) * sx, (hit.rect.top - bounds.top) * sy,
                        (hit.rect.right - hit.rect.left) * sx, (hit.rect.bottom - hit.rect.top) * sy);
            }
            if (next != mOutline)
            {
                const QRect dirty = mOutline.toAlignedRect().united(next.toAlignedRect()).adjusted(-5,-5,5,5);
                mOutline = next;
                update(dirty);
            }
        }

        bool excludeDialog(const RECT &dialogBounds)
        {
            const HWND hwnd = reinterpret_cast<HWND>(winId());
            RECT bounds = {};
            if (!GetWindowRect(hwnd, &bounds))
                return false;

            const QSize size(bounds.right - bounds.left, bounds.bottom - bounds.top);
            RECT intersection = {};
            QRect hole;
            if (IntersectRect(&intersection, &bounds, &dialogBounds))
                hole = QRect(intersection.left - bounds.left, intersection.top - bounds.top,
                        intersection.right - intersection.left, intersection.bottom - intersection.top);
            if (hole == mDialogHole && (hole.isEmpty() || size == mMaskedSize))
                return true;

            // The overlay is an owned top-level HWND, so Windows may keep it
            // above its owner even after a raise(). Remove the dialog from the
            // overlay's native region, using physical pixels on each monitor.
            if (hole.isEmpty())
            {
                if (!SetWindowRgn(hwnd, nullptr, TRUE))
                    return false;
            }
            else
            {
                HRGN region = CreateRectRgn(0, 0, size.width(), size.height());
                HRGN cutout = CreateRectRgn(hole.x(), hole.y(),
                        hole.x() + hole.width(), hole.y() + hole.height());
                const bool ok = region && cutout
                        && CombineRgn(region, region, cutout, RGN_DIFF) != ERROR
                        && SetWindowRgn(hwnd, region, TRUE);
                if (cutout)
                    DeleteObject(cutout);
                if (!ok)
                {
                    if (region)
                        DeleteObject(region);
                    return false;
                }
                // SetWindowRgn owns region after success.
            }
            mDialogHole = hole;
            mMaskedSize = size;
            return true;
        }

        std::function<void(HWND)> picked;
    protected:
        void paintEvent(QPaintEvent *) override
        {
            QPainter painter(this);
            painter.fillRect(rect(), QColor(0,0,0,12));
            if (mOutline.isEmpty())
                return;
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(Qt::white, 4));
            painter.drawRect(mOutline.adjusted(2,2,-2,-2));
            painter.setPen(QPen(UBUiTheme::blue(), 2));
            painter.drawRect(mOutline.adjusted(2,2,-2,-2));
        }

        void mousePressEvent(QMouseEvent *event) override
        {
            POINT point = {};
            mPressed = event->button() == Qt::LeftButton && nativePoint(event->pos(), point)
                    ? captureWindowAt(point).window : nullptr;
            event->accept();
        }

        void mouseReleaseEvent(QMouseEvent *event) override
        {
            POINT point = {};
            if (event->button() == Qt::LeftButton && nativePoint(event->pos(), point))
            {
                const HWND current = captureWindowAt(point).window;
                if (current && current == mPressed && picked)
                    picked(current);
            }
            mPressed = nullptr;
            event->accept();
        }
    private:
        bool nativePoint(const QPoint &local, POINT &point)
        {
            RECT bounds = {};
            if (!rect().contains(local) || !GetWindowRect(reinterpret_cast<HWND>(winId()), &bounds))
                return false;
            point.x = bounds.left + qRound(local.x() * qreal(bounds.right - bounds.left) / width());
            point.y = bounds.top + qRound(local.y() * qreal(bounds.bottom - bounds.top) / height());
            return true;
        }
        QRectF mOutline;
        QRect mDialogHole;
        QSize mMaskedSize;
        HWND mPressed = nullptr;
    };

    HWND pickCaptureWindow(QWidget *parent, bool &useList)
    {
        QDialog dialog(parent, Qt::Dialog | Qt::WindowStaysOnTopHint);
        dialog.setObjectName(QStringLiteral("windowPickDialog"));
        dialog.setWindowTitle(QStringLiteral("选择录制窗口"));
        auto *layout = new QVBoxLayout(&dialog);
        layout->addWidget(new QLabel(QStringLiteral("将鼠标移到目标窗口，蓝框出现后单击。\n按 Esc 取消，或从列表选择。"), &dialog));
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, &dialog);
        buttons->button(QDialogButtonBox::Cancel)->setText(QStringLiteral("取消"));
        auto *list = buttons->addButton(QStringLiteral("从列表选择"), QDialogButtonBox::ActionRole);
        layout->addWidget(buttons);
        QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        QObject::connect(list, &QPushButton::clicked, &dialog, [&]{ useList = true; dialog.accept(); });
        HWND selected = nullptr;
        QList<WindowPickOverlay*> overlays;
        for (QScreen *screen : QGuiApplication::screens())
        {
            auto *overlay = new WindowPickOverlay(&dialog, screen);
            overlay->picked = [&](HWND window){ selected = window; dialog.accept(); };
            overlays << overlay;
            overlay->show();
        }
        // If display topology changes, remove every overlay and re-enter the
        // picker from the toolbar rather than leaving an orphan input surface.
        QObject::connect(qApp, &QGuiApplication::screenRemoved, &dialog, &QDialog::reject);
        QObject::connect(qApp, &QGuiApplication::screenAdded, &dialog, &QDialog::reject);
        QScreen *screen = QGuiApplication::screenAt(QCursor::pos());
        if (!screen)
            screen = QGuiApplication::primaryScreen();
        dialog.adjustSize();
        if (screen)
        {
            const QRect area = screen->availableGeometry();
            dialog.move(area.center().x() - dialog.width()/2, area.top() + 18);
        }
        const HWND dialogWindow = reinterpret_cast<HWND>(dialog.winId());
        const auto syncCutouts = [&](RECT &dialogBounds) {
            if (!GetWindowRect(dialogWindow, &dialogBounds))
                return false;
            for (auto *overlay : overlays)
                if (!overlay->excludeDialog(dialogBounds))
                    return false;
            return true;
        };
        RECT dialogBounds = {};
        if (!syncCutouts(dialogBounds))
        {
            useList = true;
            return nullptr;
        }
        const auto repositionCutouts = [&] {
            RECT bounds = {};
            if (dialog.isVisible() && !syncCutouts(bounds))
            {
                useList = true;
                dialog.accept();
            }
        };
        auto *dialogHandle = dialog.windowHandle();
        QObject::connect(dialogHandle, &QWindow::xChanged, &dialog, repositionCutouts);
        QObject::connect(dialogHandle, &QWindow::yChanged, &dialog, repositionCutouts);
        QObject::connect(dialogHandle, &QWindow::widthChanged, &dialog, repositionCutouts);
        QObject::connect(dialogHandle, &QWindow::heightChanged, &dialog, repositionCutouts);
        QTimer hover;
        QObject::connect(&hover, &QTimer::timeout, &dialog, [&]{
            RECT bounds = {};
            if (!syncCutouts(bounds))
            {
                useList = true;
                dialog.accept();
                return;
            }
            POINT point = {};
            const WindowHit hit = GetCursorPos(&point) && !PtInRect(&bounds, point)
                    ? captureWindowAt(point) : WindowHit{};
            for (auto *overlay : overlays)
                overlay->outline(hit);
        });
        hover.start(60);
        dialog.exec();
        return selected;
    }

    bool previewHasPixels(const QImage &image)
    {
        if (image.isNull())
            return false;
        for (int y = 0; y < image.height(); ++y)
        {
            const auto *line = reinterpret_cast<const QRgb*>(image.constScanLine(y));
            for (int x = 0; x < image.width(); ++x)
                if (line[x] & 0x00ffffff)
                    return true;
        }
        return false;
    }

    enum class PreviewResult { Cancelled, Retry, Confirmed };

    PreviewResult previewCaptureWindow(QWidget *parent, HWND window, DWORD processId)
    {
        QDialog dialog(parent, Qt::Dialog | Qt::WindowStaysOnTopHint);
        dialog.setObjectName(QStringLiteral("windowCapturePreview"));
        dialog.setWindowTitle(QStringLiteral("确认录制窗口"));
        auto *layout = new QVBoxLayout(&dialog);
        layout->setSizeConstraint(QLayout::SetMinimumSize);
        auto *status = new QLabel(QStringLiteral("正在检查窗口画面…"), &dialog);
        status->setWordWrap(true);
        status->setTextFormat(Qt::PlainText);
        status->setMinimumWidth(350);
        layout->addWidget(status);
        auto *preview = new QLabel(&dialog);
        preview->setAlignment(Qt::AlignCenter);
        preview->hide();
        layout->addWidget(preview);
        auto *buttons = new QDialogButtonBox(&dialog);
        auto *confirm = buttons->addButton(QStringLiteral("使用此窗口"), QDialogButtonBox::AcceptRole);
        auto *retry = buttons->addButton(QStringLiteral("重新选择"), QDialogButtonBox::ActionRole);
        buttons->addButton(QStringLiteral("取消"), QDialogButtonBox::RejectRole);
        confirm->setEnabled(false);
        layout->addWidget(buttons);
        QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        QObject::connect(retry, &QPushButton::clicked, &dialog, [&]{ dialog.done(2); });
        const auto failure = [&]{
            status->setText(QStringLiteral("未抓到有效的窗口画面。请恢复目标窗口后重试，或取消并改用选区录制。不会自动切换录制范围。"));
            layout->activate();
            dialog.adjustSize();
        };

        // PrintWindow executes target-owned drawing code. Keep it off the UI
        // thread and cap abandoned previews at one if a target stops responding.
        static std::weak_ptr<int> activeProbe;
        std::future<QImage> result;
        DWORD affinity = WDA_NONE;
        if (GetWindowDisplayAffinity(window, &affinity) && affinity != WDA_NONE)
            failure();
        else if (activeProbe.expired())
        {
            auto guard = std::make_shared<int>(0);
            activeProbe = guard;
            std::packaged_task<QImage()> task([window, processId, guard] {
                DWORD pid = 0;
                RECT rect = {};
                if (!captureWindowRect(window, rect, &pid) || pid != processId)
                    return QImage{};
                const QImage image = captureNativeWindowImage(window);
                return previewHasPixels(image) ? image.scaled(720, 420, Qt::KeepAspectRatio, Qt::SmoothTransformation) : QImage{};
            });
            try
            {
                auto pending = task.get_future();
                std::thread(std::move(task)).detach();
                result = std::move(pending);
            }
            catch (const std::system_error &)
            {
                failure();
            }
        }
        else
            status->setText(QStringLiteral("上一个窗口仍未响应。请让该应用恢复响应后重试，或改用选区录制。"));

        QElapsedTimer elapsed;
        elapsed.start();
        QTimer poll;
        QObject::connect(&poll, &QTimer::timeout, &dialog, [&]{
            if (result.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready)
            {
                poll.stop();
                QImage image;
                try { image = result.get(); } catch (...) { failure(); return; }
                if (image.isNull()) { failure(); return; }
                QScreen *screen = dialog.screen();
                const QSize limit = screen ? screen->availableGeometry().size() * .7 : QSize(720,420);
                if (image.width() > limit.width() || image.height() > limit.height())
                    image = image.scaled(limit, Qt::KeepAspectRatio, Qt::SmoothTransformation);
                preview->setPixmap(QPixmap::fromImage(image));
                preview->show();
                status->setText(QStringLiteral("%1\n请确认画面正确，录制期间不要最小化目标窗口。").arg(captureWindowTitle(window).left(160)));
                confirm->setEnabled(true);
                layout->activate();
                dialog.adjustSize();
            }
            else if (elapsed.elapsed() >= 4000)
            {
                poll.stop();
                failure();
            }
        });
        if (result.valid())
            poll.start(40);
        const int choice = execCenteredDialog(&dialog);
        return choice == QDialog::Accepted && confirm->isEnabled() ? PreviewResult::Confirmed
                : choice == 2 ? PreviewResult::Retry : PreviewResult::Cancelled;
    }
#endif
}

UBPodcastController* UBPodcastController::sInstance = 0;

unsigned int UBPodcastController::sBackgroundColor = 0x00000000;  // BBGGRRAA


UBPodcastController::UBPodcastController(QObject* pParent)
    : QObject(pParent)
    , mVideoEncoder(0)
    , mInitialized(false)
    , mEmptyChapter(true)
    , mVideoFramesPerSecondAtStart(30)
    , mVideoFrameSizeAtStart(1024, 768)
    , mVideoBitsPerSecondAtStart(12000000)
    , mSourceWidget(0)
    , mIsDesktopMode(false)
    , mSourceScene(0)
    , mScreenGrabingTimerEventID(0)
    , mRecordingProgressTimerEventID(0)
    , mRecordingPalette(0)
    , mCameraPreview(0)
    , mRecordingAreaIndicator(0)
    , mCleanScreenRecording(new UBCleanScreenRecording(this))
    , mRecordingState(Stopped)
    , mApplicationIsClosing(false)
    , mDefaultAudioInputDeviceAction(0)
    , mNoAudioInputDeviceAction(0)
    , mSmallVideoSizeAction(0)
    , mMediumVideoSizeAction(0)
    , mFullVideoSizeAction(0)
    , mFullScreenCaptureAction(0)
    , mAreaCaptureAction(0)
    , mApplicationWindowCaptureAction(0)
    , mDesktopCaptureMode(FullScreenCapture)
    , mDesktopCapturePrepared(false)
    , mDesktopCaptureWindowId(0)
{
#ifdef Q_OS_WIN
    mDesktopPenPassthroughAction = new QAction(QStringLiteral("仅录制：关"), this);
    mDesktopPenPassthroughAction->setObjectName(QStringLiteral("actionDesktopPenPassthrough"));
    mDesktopPenPassthroughAction->setCheckable(true);
    mDesktopPenPassthroughAction->setVisible(false);
    mDesktopPenPassthroughAction->setToolTip(
            QStringLiteral("关闭 OpenBoard 桌面批注，让手写板直接在目标应用里书写。取消勾选可恢复批注工具。"));
    connect(mDesktopPenPassthroughAction, &QAction::triggered,
            this, &UBPodcastController::setDesktopPenPassthrough);
    connect(mDesktopPenPassthroughAction, &QAction::toggled, this, [this](bool checked) {
        mDesktopPenPassthroughAction->setText(checked
                ? QStringLiteral("仅录制：开") : QStringLiteral("仅录制：关"));
    });
#endif
    mReturnToBoardAction = new QAction(QStringLiteral("返回白板"), this);
    mReturnToBoardAction->setObjectName(QStringLiteral("actionRecordingReturnToBoard"));
    mReturnToBoardAction->setToolTip(QStringLiteral("返回当前白板页面"));
    mReturnToBoardAction->setVisible(false);
    connect(mReturnToBoardAction, &QAction::triggered, this, [this] {
        if (!mIsDesktopMode || mApplicationIsClosing || mRecordingState != Stopped
                || QApplication::activeModalWidget())
            return;
        UBApplication::applicationController->showBoard();
        UBApplication::mainWindow->raise();
        UBApplication::mainWindow->activateWindow();
    });

    connect(UBApplication::applicationController, SIGNAL(mainModeChanged(UBApplicationController::MainMode)),
            this, SLOT(applicationMainModeChanged(UBApplicationController::MainMode)));

    connect(UBApplication::applicationController, SIGNAL(desktopMode(bool)),
            this, SLOT(applicationDesktopMode(bool)));

    connect(UBApplication::webController, SIGNAL(activeWebPageChanged(WebView*)),
            this, SLOT(webActiveWebPageChanged(WebView*)));

    connect(UBApplication::app(), SIGNAL(lastWindowClosed()),
            this, SLOT(applicationAboutToQuit()));
    // Menu Exit calls QCoreApplication::quit() directly and need not close a
    // window first. Both exit routes must finish the recording synchronously.
    connect(UBApplication::app(), SIGNAL(aboutToQuit()),
            this, SLOT(applicationAboutToQuit()));

    // Shortcuts are available before the palette is first shown. Bind once
    // at controller startup so every start path can restore the controls.
    connect(UBApplication::mainWindow->actionPodcastRecord, &QAction::triggered,
            this, &UBPodcastController::recordToggled);
    connect(UBApplication::mainWindow->actionPodcastPause, &QAction::triggered,
            this, &UBPodcastController::pauseToggled);
    connect(mCleanScreenRecording, &UBCleanScreenRecording::pauseRequested, this, [this] {
        if (mRestartConfirmationOpen) return;
        if (mRecordingState == Recording) pause();
        else if (mRecordingState == Paused) unpause();
    });
    connect(mCleanScreenRecording, &UBCleanScreenRecording::stopRequested, this, [this] {
        if (!mRestartConfirmationOpen) stop();
    });
    connect(mCleanScreenRecording, &UBCleanScreenRecording::exclusionFailed, this,
            [this](const QString &reason) {
        if (mRecordingState == Recording && mCleanScreenRecording->prepared()
                && !mCleanScreenRecording->captureReady())
        {
            pause();
            UBApplication::showMessage(tr("录制已暂停：%1").arg(reason), false);
        }
    }, Qt::QueuedConnection);

}

UBPodcastController::~UBPodcastController()
{
    mApplicationIsClosing = true;
    delete mCleanScreenRecording;
    delete mRecordingAreaIndicator;
    mRecordingAreaIndicator = nullptr;
    delete mCameraPreview;
    mCameraPreview = 0;
    delete mRecordingPalette;
    mRecordingPalette = 0;
}


void UBPodcastController::applicationAboutToQuit()
{
    mApplicationIsClosing = true;

    if(mRecordingState == Recording || mRecordingState == Paused)
    {
        stop();
    }

    // lastWindowClosed can be followed immediately by event-loop termination.
    // Finish the container and auto-save now, including a stop already in flight.
    if (mVideoEncoder)
        mVideoEncoder->finishPendingRecording();
}


void UBPodcastController::groupActionTriggered(QAction* action)
{
    Q_UNUSED(action);
    updateActionState();
}


void UBPodcastController::updateActionState()
{
    if (mSmallVideoSizeAction && mSmallVideoSizeAction->isChecked())
        UBSettings::settings()->podcastVideoSize->set("Small");
    else if (mFullVideoSizeAction && mFullVideoSizeAction->isChecked())
        UBSettings::settings()->podcastVideoSize->set("Full");
    else
        UBSettings::settings()->podcastVideoSize->set("Medium");

    if (mDefaultAudioInputDeviceAction && mDefaultAudioInputDeviceAction->isChecked())
         selectAudioInputDevice(QStringLiteral("Default"));
    else if (mNoAudioInputDeviceAction && mNoAudioInputDeviceAction->isChecked())
         selectAudioInputDevice(QStringLiteral("None"));
    else
    {
        foreach(QAction* action, mAudioInputDevicesActions)
        {
            if (action->isChecked())
            {
                selectAudioInputDevice(action->data().toString().isEmpty()
                        ? action->text() : action->data().toString());
                break;
            }
        }
    }

}

void UBPodcastController::widgetSizeChanged(const QSizeF size)
{
    qDebug() << "widgetSizeChanged to" << size << "video" << mVideoFrameSizeAtStart;
    mInitialized = false;
    mViewToVideoTransform.reset();

    QSizeF videoFrameSize(mVideoFrameSizeAtStart);
    qreal scaleHorizontal = videoFrameSize.width() / size.width();
    qreal scaleVertical = videoFrameSize.height() / size.height();
    qreal scale = qMin(scaleHorizontal, scaleVertical);

    mViewToVideoTransform.scale(scale, scale);

    QSizeF scaledWidgetSize = size * scale;
    int offsetX = (videoFrameSize.width() - scaledWidgetSize.width()) / 2;
    int offsetY = (videoFrameSize.height() - scaledWidgetSize.height()) / 2;

    mViewToVideoTransform.translate(offsetX / scale, offsetY / scale);
}


void UBPodcastController::setSourceWidget(QWidget* pWidget)
{
    if (mSourceWidget != pWidget)
    {
        // cleanup timer and event filter
        if (mScreenGrabingTimerEventID)
        {
            killTimer(mScreenGrabingTimerEventID);
            mScreenGrabingTimerEventID = 0;
        }

        if (mSourceWidget)
        {
            mSourceWidget->removeEventFilter(this);
        }

        // setup new source widget
        mSourceWidget = pWidget;
        mInitialized = false;
        mViewToVideoTransform.reset();
        mLatestCapture.fill(sBackgroundColor);

        if (mSourceWidget)
        {
            widgetSizeChanged(mSourceWidget->size());

            UBBoardView *bv = qobject_cast<UBBoardView *>(mSourceWidget);

            if (bv && !mIsDesktopMode)
            {
                connect(UBApplication::boardController, SIGNAL(activeSceneChanged()), this, SLOT(activeSceneChanged()));
                connect(UBApplication::boardController, SIGNAL(backgroundChanged()), this, SLOT(sceneBackgroundChanged()));

                activeSceneChanged();
            }
            else
            {
                disconnect(UBApplication::boardController, SIGNAL(activeSceneChanged()), this, SLOT(activeSceneChanged()));
                disconnect(UBApplication::boardController, SIGNAL(backgroundChanged()), this, SLOT(sceneBackgroundChanged()));

                mSourceScene = nullptr;

                startNextChapter();

            }

            mSourceWidget->installEventFilter(this);

            // Source switching stopped the old timer above. The whiteboard
            // also needs periodic frames for its cursor and camera overlay,
            // even while no scene item is changing. Keep it ready during pause
            // so resuming after a source switch resumes capture as well.
            if (mRecordingState == Recording || mRecordingState == Paused)
                mScreenGrabingTimerEventID = startTimer(1000 / mVideoFramesPerSecondAtStart);
        }
    }
}


UBPodcastController* UBPodcastController::instance()
{
    if(!sInstance)
        sInstance = new UBPodcastController(UBApplication::staticMemoryCleaner);

    return sInstance;
}


void UBPodcastController::start()
{
    if (mRecordingState == Stopped && !mStarting && !mApplicationIsClosing)
    {
        QScopedValueRollback<bool> starting(mStarting, true);
        // Shortcuts and restart need the same accessible controls as a click.
        // Create them before selecting any full-screen capture exclusions.
        toggleRecordingPalette(true);
        mInitialized = false;
        mEmptyChapter = true;
        mEncodingError.clear();
        mCaptureFailureStartedAt = -1;
        stopRecordingTimers();
        mMonotonicTimer.invalidate();
        mRecordingClock = UBRecordingClock();
        mSuggestedRecordingFilePath.clear();

        // Starting a recording used to call applicationMainModeChanged()
        // unconditionally.  In desktop mode that reset mIsDesktopMode and
        // switched the source back to the board, so the resulting video still
        // contained the whiteboard.  Preserve the actual mode at the moment
        // the user presses Record and size the video from that source.
        const bool desktopRecording = UBApplication::applicationController->isShowingDesktop();

#ifdef Q_OS_WIN
        // A selected application may have been closed or minimized while the
        // user was preparing the lesson.  Re-open the picker instead of
        // silently producing an empty or full-screen recording.
        if (desktopRecording
                && mDesktopCaptureMode == ApplicationWindowCapture
                && mDesktopCapturePrepared)
        {
            HWND targetWindow = reinterpret_cast<HWND>(mDesktopCaptureWindowId);
            if (!targetWindow || !IsWindow(targetWindow) || IsIconic(targetWindow))
                mDesktopCapturePrepared = false;
        }
#endif

        if (desktopRecording && !mDesktopCapturePrepared
                && !prepareDesktopCapture())
        {
            QSignalBlocker blocker(UBApplication::mainWindow->actionPodcastRecord);
            UBApplication::mainWindow->actionPodcastRecord->setChecked(false);
            if (mRecordingPalette)
            {
                mRecordingPalette->show();
                mRecordingPalette->raise();
            }
            return;
        }

        if (desktopRecording && mDesktopCaptureMode == FullScreenCapture
                && !prepareCleanScreenRecording())
        {
            const QString reason = mCleanScreenRecording->lastError();
            mCleanScreenRecording->finish();
            QSignalBlocker blocker(UBApplication::mainWindow->actionPodcastRecord);
            UBApplication::mainWindow->actionPodcastRecord->setChecked(false);
            QMessageBox::warning(mRecordingPalette, tr("无法开始全屏录制"), reason);
            return;
        }

        // Area/window selection may change the source rectangle after the
        // camera was enabled. Keep the on-screen avatar inside the exact
        // region that will be recorded.
        if (mCameraPreview && mCameraPreview->isVisible())
            positionCameraPreview();

        const QSize sourceSize = desktopRecording
                ? currentDesktopCaptureRect().size()
                : UBApplication::boardController->controlView()->size();

        QSize recommendedSize(1024, 768);

        // Older OpenBoard profiles were fixed at 10 fps, which makes pen
        // strokes and cursor movement visibly judder. Keep explicit modern
        // values configurable, but transparently upgrade the legacy default.
        const int configuredFramesPerSecond =
                UBSettings::settings()->podcastFramesPerSecond->get().toInt();
        mVideoFramesPerSecondAtStart = configuredFramesPerSecond <= 10
                ? 30 : qBound(15, configuredFramesPerSecond, 60);

        int fullBitRate = UBSettings::settings()->podcastWindowsMediaBitsPerSecond->get().toInt();
        // Migrate the former 1.7 Mbps ceiling. At native 1080p resolution it
        // visibly softens small text and thin handwriting.
        if (fullBitRate <= 1700000)
            fullBitRate = 12000000;

        if (mSmallVideoSizeAction && mSmallVideoSizeAction->isChecked())
        {
            recommendedSize = QSize(640, 480);
            mVideoBitsPerSecondAtStart = fullBitRate / 4;
        }
        else if (mMediumVideoSizeAction && mMediumVideoSizeAction->isChecked())
        {
            recommendedSize = QSize(1024, 768);
            mVideoBitsPerSecondAtStart = fullBitRate / 2;
        }
        else if (mFullVideoSizeAction && mFullVideoSizeAction->isChecked())
        {
            recommendedSize = sourceSize;
            mVideoBitsPerSecondAtStart = fullBitRate;
        }

        QSize scaledSourceSize = sourceSize;
        scaledSourceSize.scale(recommendedSize, Qt::KeepAspectRatio);

        // Video width/height should be a multiple of 4

        int width = scaledSourceSize.width();
        int height = scaledSourceSize.height();

        if (width % 4 != 0)
                width = ((width / 4) * 4);

        if (height % 4 != 0)
                height = ((height / 4) * 4);

        mVideoFrameSizeAtStart = QSize(width, height);

        if (desktopRecording)
        {
            mIsDesktopMode = true;
            setSourceWidget(UBApplication::displayManager->widget(ScreenRole::Desktop));
        }
        else
        {
            applicationMainModeChanged(UBApplication::applicationController->displayMode());
            // stop() detached the scene. On a same-widget restart the source
            // setter is intentionally a no-op, so reattach the board explicitly.
            if (!mSourceScene && qobject_cast<UBBoardView *>(mSourceWidget))
                activeSceneChanged();
        }

        // setSourceWidget() is intentionally a no-op when the source pointer
        // has not changed, but the selected output resolution may have.  Keep
        // the source-to-video transform in sync for every new recording.
        widgetSizeChanged(sourceSize);

#ifdef Q_OS_WIN
        // Encode H.264/AAC directly into MP4. This avoids the former WMV ->
        // MP4 post-processing pass and keeps both streams on one timeline.
        mVideoEncoder = new UBFFmpegVideoEncoder(this);  //deleted on stop
#elif defined(Q_OS_OSX)
        mVideoEncoder = new UBFFmpegVideoEncoder(this);
#elif defined(Q_OS_LINUX)
        mVideoEncoder = new UBFFmpegVideoEncoder(this);
#endif

        if (mVideoEncoder)
        {
            connect(mVideoEncoder, SIGNAL(encodingStatus(const QString&)), this, SLOT(encodingStatus(const QString&)));
            connect(mVideoEncoder, SIGNAL(encodingFinished(bool)), this, SLOT(encodingFinished(bool)));
            // Failure may occur while newPixmap() is still on the stack. Stop
            // on the next event-loop turn rather than destroying its encoder
            // reentrantly from a worker/capture callback.
            connect(mVideoEncoder, &UBAbstractVideoEncoder::encodingError,
                    this, &UBPodcastController::encodingError, Qt::QueuedConnection);

            if(mRecordingPalette)
            {
                connect(mVideoEncoder, SIGNAL(audioLevelChanged(quint8))
                        , mRecordingPalette, SLOT(audioLevelChanged(quint8)));
            }

            // A saved USB/Bluetooth device can disappear between sessions.
            // Resolve it before opening the encoder, and persist Default so
            // both the next recording and the device menu reflect the fallback.
            // Do not change disabled sources or migrate a legacy mode after
            // changing its device preference (the setters freeze it first).
            const auto sourceMode = audioSourceMode();
            const bool microphoneEnabled = sourceMode == MicrophoneOnly
                    || sourceMode == MicrophoneAndSystem;
            const bool systemEnabled = sourceMode == SystemOnly
                    || sourceMode == MicrophoneAndSystem;
            QStringList fallbackNotices;
            const auto input = UBRecordingDeviceSelection::resolve(
                    configuredAudioInputDevice(),
                    microphoneEnabled ? audioRecordingDevices() : QStringList(),
                    microphoneEnabled);
            if (input.fellBack)
            {
                selectAudioInputDevice(input.name);
                fallbackNotices << tr("原麦克风不可用，已切换到系统默认麦克风");
                const QString name =
#ifdef Q_OS_WIN
                        systemEnabled ? UBWindowsAudioInput::defaultDeviceName(true) :
#endif
                        QMediaDevices::defaultAudioInput().description();
                if (!name.isEmpty())
                    fallbackNotices.last() += QStringLiteral("（%1）").arg(name);
            }
#ifdef Q_OS_WIN
            const auto output = UBRecordingDeviceSelection::resolve(
                    configuredAudioOutputDevice(),
                    systemEnabled ? audioOutputDevices() : QStringList(),
                    systemEnabled);
            if (output.fellBack)
            {
                selectAudioOutputDevice(output.name);
                fallbackNotices << tr("原电脑声音设备不可用，已切换到系统默认播放设备");
                const QString name = UBWindowsAudioInput::defaultDeviceName(false);
                if (!name.isEmpty())
                    fallbackNotices.last() += QStringLiteral("（%1）").arg(name);
            }
#endif
            const QString selectedInput = selectedAudioInputDevice();
            const QString selectedOutput = selectedAudioOutputDevice();
            mVideoEncoder->setRecordAudio(selectedInput != QStringLiteral("None") || selectedOutput != QStringLiteral("None"));
            mVideoEncoder->setSystemAudioDevice(selectedOutput);

            const QString recordingDevice = selectedInput == QStringLiteral("Default")
                    ? QString() : selectedInput;

            mVideoEncoder->setAudioRecordingDevice(recordingDevice);

            mVideoEncoder->setFramesPerSecond(mVideoFramesPerSecondAtStart);
            mVideoEncoder->setVideoSize(mVideoFrameSizeAtStart);
            mVideoEncoder->setVideoBitsPerSecond(mVideoBitsPerSecondAtStart);

            mPartNumber = 0;

            mPodcastRecordingPath = UBSettings::settings()->userPodcastRecordingDirectory();

            qDebug() << "mPodcastRecordingPath: " << mPodcastRecordingPath;

            QString videoFileName;
            const QString timestamp = QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss");

            mSuggestedRecordingFilePath = UBFileSystemUtils::nextAvailableFileName(
                    mPodcastRecordingPath + "/" + tr("讲题录制-%1").arg(timestamp)
                            + "." + mVideoEncoder->videoFileExtension(), " ");

            // Encode H.264/AAC directly into a unique MP4 under the system
            // temporary directory.  After the encoder has written the MP4
            // trailer and closed the file, encodingFinished() presents Save
            // As and moves the completed video to the user's chosen location.
            // Keeping the working file away from mPodcastRecordingPath avoids
            // showing an unfinished recording on the desktop.
            const QString workingDirectory = recordingWorkingDirectory();
            videoFileName = QDir(workingDirectory).filePath(
                    tr("OpenBoard录制-处理中-%1").arg(
                            QDateTime::currentDateTime().toString("yyyyMMdd-HHmmsszzz"))
                    + "." + mVideoEncoder->videoFileExtension());

            videoFileName = UBFileSystemUtils::nextAvailableFileName(videoFileName, " ");

            qDebug() << "Recording working file:" << videoFileName;

            mVideoEncoder->setVideoFileName(videoFileName);

            mLatestCapture = QImage(mVideoFrameSizeAtStart, QImage::Format_RGB32); //0xffRRGGBB

            if(mVideoEncoder->start())
            {
                mMonotonicTimer.start();
                mRecordingClock.start(0);
                mRecordingProgressTimerEventID = startTimer(100);
                emit recordingProgressChanged(0);
                setRecordingState(Recording);

                // Keep producing frames even when the board itself is unchanged,
                // so cursor movement used to guide an explanation is recorded.
                if (!mScreenGrabingTimerEventID)
                    mScreenGrabingTimerEventID = startTimer(1000 / mVideoFramesPerSecondAtStart);

                if (mSourceScene)
                {
                    processScenePaintEvent();
                }
                else
                {
                    processScreenGrabingTimerEvent();
                }
                if (!fallbackNotices.isEmpty())
                    UBApplication::showMessage(fallbackNotices.join(QStringLiteral("；")), false);
            }
            else
            {
                const QString error = mVideoEncoder->lastErrorMessage();
                mCleanScreenRecording->finish();
                UBAbstractVideoEncoder *failedEncoder = mVideoEncoder;
                mVideoEncoder = nullptr;
                disconnect(failedEncoder, nullptr, this, nullptr);
                failedEncoder->deleteLater();
                stopRecordingTimers();
                mMonotonicTimer.invalidate();
                {
                    QSignalBlocker blocker(UBApplication::mainWindow->actionPodcastRecord);
                    UBApplication::mainWindow->actionPodcastRecord->setChecked(false);
                }
                emit recordingStateChanged(Stopped);
                UBApplication::showMessage(tr("Failed to start encoder (%1)").arg(error), false);
                // A transient board message can be missed or obscured by the
                // recording palette. A failed start must never look like an
                // unresponsive Record button, or fall back to silent video.
                QMessageBox errorDialog(QMessageBox::Warning, tr("无法开始录制"),
                        error.isEmpty() ? tr("无法初始化录制设备，请检查录制设置中的声音设备。") : error,
                        QMessageBox::Ok, mRecordingPalette
                                ? static_cast<QWidget*>(mRecordingPalette) : UBApplication::mainWindow);
                errorDialog.setTextFormat(Qt::PlainText);
                execCenteredDialog(&errorDialog);
            }
        }
        else
        {
            stopRecordingTimers();
            QSignalBlocker blocker(UBApplication::mainWindow->actionPodcastRecord);
            UBApplication::mainWindow->actionPodcastRecord->setChecked(false);
            emit recordingStateChanged(Stopped);
            UBApplication::showMessage(tr("No Podcast encoder available ..."), false);
            mCleanScreenRecording->finish();
        }
    }
}

void UBPodcastController::pause()
{
    if (mVideoEncoder && mRecordingState == Recording && mVideoEncoder->canPause())
    {
        // A user can pause before Qt delivers a queued scene-change signal.
        if (mSourceScene && !mIsDesktopMode)
            mInitialized = false;
        sendLatestPixmapToEncoder();

        if (mVideoEncoder->pause())
        {
            mCaptureFailureStartedAt = -1;
            mRecordingClock.pause(mMonotonicTimer.elapsed());
            setRecordingState(Paused);
            emit recordingProgressChanged(elapsedRecordingMs());
        }
    }
}


void UBPodcastController::unpause()
{
    if (mVideoEncoder && mRecordingState == Paused && mVideoEncoder->canPause())
    {
        if (mVideoEncoder->unpause())
        {
             mCaptureFailureStartedAt = -1;
             mRecordingClock.resume(mMonotonicTimer.elapsed());
             setRecordingState(Recording);
             // Refresh content that may have changed during the pause.
             mInitialized = false;
             if (mSourceScene && !mIsDesktopMode)
                 processScenePaintEvent();
             else
                 processScreenGrabingTimerEvent();
        }
    }
}


void UBPodcastController::stop()
{
    if ((mRecordingState == Recording || mRecordingState == Paused) && mVideoEncoder)
    {
        const bool stoppedWhilePaused = (mRecordingState == Paused);

        stopRecordingTimers();
        mRecordingClock.stop(mMonotonicTimer.elapsed());
        emit recordingProgressChanged(elapsedRecordingMs());

        // pause() already submits the last visible frame before stopping the
        // capture clock. If recording is ended without resuming, submitting
        // another frame here would use wall-clock time that still includes
        // the paused interval and artificially extend the MP4 duration.
        if (!stoppedWhilePaused && mEncodingError.isEmpty())
        {
            if (mSourceScene && !mIsDesktopMode)
                mInitialized = false;
            sendLatestPixmapToEncoder();
        }

        setRecordingState(Stopping);

        // The final video frame has already been submitted. Hand the desktop
        // back to normal mouse interaction before finalization can open a
        // native Save As dialog. Restart intentionally preserves the tool.
        if (!mRestartRequested && !mApplicationIsClosing)
            restoreDesktopPointerAfterRecording(mIsDesktopMode);

        mVideoEncoder->stop();
    }

    if (mSourceScene)
        disconnect(mSourceScene.get(), SIGNAL(changed(const QList<QRectF>&)),
                this, SLOT(sceneChanged(const QList<QRectF> &)));
    mSourceScene = nullptr;
}

void UBPodcastController::restart()
{
    if (mApplicationIsClosing || mRestartConfirmationOpen || mRestartRequested
            || !mVideoEncoder || (mRecordingState != Recording && mRecordingState != Paused))
        return;

    const QPointer<UBAbstractVideoEncoder> previousEncoder = mVideoEncoder;
    const bool wasRecording = mRecordingState == Recording;
    // Do not include the confirmation dialog or time spent deciding in the clip.
    if (wasRecording) pause();
    if (previousEncoder != mVideoEncoder || mRecordingState != Paused)
        return;

    mRestartConfirmationOpen = true;
    QMessageBox confirmation(QMessageBox::Question, QStringLiteral("重新录制"),
            QStringLiteral("重新录制会丢弃本次尚未保存的视频，并从 00:00 自动重新开始。\n\n录制范围、声音、画质和当前笔迹保持不变。"),
            QMessageBox::Yes | QMessageBox::Cancel, mRecordingPalette);
    confirmation.setObjectName(QStringLiteral("restartRecordingConfirmation"));
    confirmation.setTextFormat(Qt::PlainText);
    confirmation.setWindowModality(Qt::ApplicationModal);
    confirmation.setDefaultButton(QMessageBox::Cancel);
    confirmation.button(QMessageBox::Yes)->setText(QStringLiteral("丢弃并重录"));
    confirmation.button(QMessageBox::Cancel)->setText(QStringLiteral("取消"));
    const bool confirmed = execCenteredDialog(&confirmation) == QMessageBox::Yes;
    mRestartConfirmationOpen = false;

    // An encoder failure or application shutdown can finish this session while
    // a modal dialog is open. Never act on a replacement/stale encoder.
    if (mApplicationIsClosing || previousEncoder != mVideoEncoder || !mVideoEncoder
            || (mRecordingState != Recording && mRecordingState != Paused))
        return;

    if (!confirmed)
    {
        if (wasRecording && mRecordingState == Paused) unpause();
        return;
    }

    mRestartRequested = true;
    UBApplication::showMessage(QStringLiteral("正在准备重新录制…"), true);
    stop();
}

void UBPodcastController::completeRecordingRestart(const QString &workingFilePath)
{
    // The previous encoder and all its children have now been destroyed. Only
    // this session's owned temporary file is discarded; saved videos are never touched.
    if (QFileInfo::exists(workingFilePath) && !QFile::remove(workingFilePath))
    {
        setRecordingState(Stopped);
        if (!mApplicationIsClosing)
            UBApplication::showMessage(QStringLiteral("无法清理上一段临时录制，未开始重录。文件已保留：%1")
                    .arg(QDir::toNativeSeparators(workingFilePath)), false);
        return;
    }

    setRecordingState(Stopped);
    if (!mApplicationIsClosing)
    {
        start();
        if (mRecordingState == Recording)
            UBApplication::showMessage(QStringLiteral("已重新开始录制，上一段未保存的视频已丢弃。"), false);
    }
}


bool UBPodcastController::eventFilter(QObject *obj, QEvent *event)
{
    if ((mRecordingState == Recording || mRecordingState == Paused)
            && event->type() == QEvent::Resize && obj == mSourceWidget)
    {
        QResizeEvent *resizeEvent = static_cast<QResizeEvent*>(event);
        widgetSizeChanged(resizeEvent->size());
    }

    if (obj == mCameraPreview) {
        // A floating preview must never cover the user's only Stop button.
        if (mRecordingPalette && mRecordingPalette->isVisible()
                && (event->type() == QEvent::Move || event->type() == QEvent::Resize)
                && mCameraPreview->geometry().intersects(mRecordingPalette->geometry()))
            mRecordingPalette->reveal();
        return false;
    }
    // Hiding the controls during a modal used to consume the only recovery
    // request. The last dialog unblocks its owner even if focus does not move.
    if (event->type() == QEvent::WindowUnblocked && needsRecordingControls())
        scheduleOverlayUpdate();
    if (event->type() == QEvent::Resize || event->type() == QEvent::Move
            || event->type() == QEvent::Show || event->type() == QEvent::WindowStateChange
            || event->type() == QEvent::ScreenChangeInternal)
        scheduleOverlayUpdate();

    return QObject::eventFilter(obj, event);
}


void UBPodcastController::activeSceneChanged()
{
    if (mSourceScene)
    {
        disconnect(mSourceScene.get(), SIGNAL(changed(const QList<QRectF>&)),
                this, SLOT(sceneChanged(const QList<QRectF> &)));
    }

    mSourceScene = UBApplication::boardController->activeScene();

    if (auto* view = qobject_cast<UBBoardView*>(mSourceWidget))
        connect(view, &UBBoardView::painted, this, &UBPodcastController::boardPainted, Qt::UniqueConnection);
    connect(mSourceScene.get(), SIGNAL(changed(const QList<QRectF>&)),
        this, SLOT(sceneChanged(const QList<QRectF> &)));

    mInitialized = false;

    startNextChapter();

    processScenePaintEvent();
}

void UBPodcastController::sceneBackgroundChanged()
{
    UBBoardView *bv = qobject_cast<UBBoardView*>(mSourceWidget);

    if (bv)
    {
        mInitialized = false;
    }

    processScenePaintEvent();
}


qint64 UBPodcastController::elapsedRecordingMs() const
{
    return mRecordingClock.elapsed(mMonotonicTimer.isValid() ? mMonotonicTimer.elapsed() : 0);
}


void UBPodcastController::stopRecordingTimers()
{
    if (mScreenGrabingTimerEventID)
    {
        killTimer(mScreenGrabingTimerEventID);
        mScreenGrabingTimerEventID = 0;
    }
    if (mRecordingProgressTimerEventID)
    {
        killTimer(mRecordingProgressTimerEventID);
        mRecordingProgressTimerEventID = 0;
    }
}


void UBPodcastController::startNextChapter()
{
    if (mVideoEncoder && !mEmptyChapter)
    {
        //punch chapter in
        ++mPartNumber;
        mVideoEncoder->newChapter(tr("Part %1").arg(mPartNumber), elapsedRecordingMs());
        mEmptyChapter = true;
        qDebug() << "Start chapter" << mPartNumber;
    }
}


void UBPodcastController::queueBoardDamage(const QRectF& region)
{
    if (!mInitialized || region.isEmpty()) return;
    // Coalesce the two sources of damage immediately, not on every frame.
    if (mSceneRepaintRectQueue.isEmpty())
        mSceneRepaintRectQueue.enqueue(region);
    else
        mSceneRepaintRectQueue.head() |= region;
}

void UBPodcastController::boardPainted(const QRectF& region)
{
    // During a move Qt can emit changed() with only the NEW item bounds.
    // The control view also repaints vacated pixels. Use those coordinates
    // as damage, but still render only scene content on the capture clock.
    if (mRecordingState == Recording && mSourceScene && !mIsDesktopMode && sender() == mSourceWidget)
        queueBoardDamage(region);
}

void UBPodcastController::sceneChanged(const QList<QRectF> & region)
{
    if(mRecordingState != Recording)
        return;

    UBBoardView *bv = qobject_cast<UBBoardView *>(mSourceWidget);
    if (bv && !mIsDesktopMode && mSourceScene)
    {
        // The regular capture clock consumes changes once per output frame.
        // A null scene update denotes an invalidation of the entire scene.
        const QRectF viewportRect = bv->mapToScene(bv->viewport()->rect()).boundingRect();
        for (const QRectF &rect : region)
        {
            if (rect.isNull())
            {
                mInitialized = false;
                break;
            }
            queueBoardDamage(rect.intersected(viewportRect));
        }
    }
}


void UBPodcastController::processScenePaintEvent()
{
    if (mRecordingState == Recording && mSourceScene && !mIsDesktopMode)
        sendLatestPixmapToEncoder();
}

bool UBPodcastController::refreshBoardCapture()
{
    auto *bv = qobject_cast<UBBoardView *>(mSourceWidget);
    if (!bv || bv->viewport()->size().isEmpty() || mLatestCapture.isNull())
        return false;
    const auto scene = bv->scene();
    if (!scene || scene != mSourceScene)
        return false;

    // QGraphicsView can scroll without changing any scene items or emitting
    // controlViewportChanged(). Never paint a new coordinate system over pixels
    // cached at the old origin, even on a cursor-only tick or the last frame.
    const QTransform transform = bv->viewportTransform();
    const QSize viewportSize = bv->viewport()->size();
    QRectF repaintRect;

    if (!mInitialized || transform != mCapturedViewportTransform || viewportSize != mCapturedViewportSize)
    {
        mSceneRepaintRectQueue.clear();
        repaintRect = bv->mapToScene(bv->viewport()->rect()).boundingRect();
        mLatestCapture.fill(scene->isDarkBackground() ? Qt::black : Qt::white);
    }
    else
    {
        while(mSceneRepaintRectQueue.size() > 0)
        {
            repaintRect = repaintRect.united(mSceneRepaintRectQueue.dequeue());
        }
    }

    if (!repaintRect.isNull())
    {
        QPainter p(&mLatestCapture);

        p.setTransform(mViewToVideoTransform);
        p.setTransform(transform, true);

        p.setRenderHints(QPainter::Antialiasing);
        p.setRenderHints(QPainter::SmoothPixmapTransform);

        repaintRect.adjust(-1, -1, 1, 1);

        p.setClipRect(repaintRect);

        if (scene->isDarkBackground())
            p.fillRect(repaintRect, Qt::black);
        else
            p.fillRect(repaintRect, Qt::white);

        scene->setRenderingContext(UBGraphicsScene::Podcast);

        scene->render(&p, repaintRect, repaintRect);

        scene->setRenderingContext(UBGraphicsScene::Screen);

        p.end();
        mCapturedViewportTransform = transform;
        mCapturedViewportSize = viewportSize;
        mInitialized = true;
    }
    return mInitialized;
}


void UBPodcastController::applicationMainModeChanged(UBApplicationController::MainMode pMode)
{
    // Restore capture affinity only. Never show/hide controls on a mode switch.
    if (mCleanScreenRecording->prepared())
        mCleanScreenRecording->finish();
    const bool wasDesktopMode = mIsDesktopMode;
    mIsDesktopMode = false;
    if (mDesktopPenPassthroughAction)
    {
        mDesktopPenPassthroughAction->setChecked(false);
        mDesktopPenPassthroughAction->setVisible(false);
    }
    mReturnToBoardAction->setVisible(false);
    if (wasDesktopMode && mRecordingPalette)
    {
        mRecordingPalette->refreshSource();
        mRecordingPalette->setNativeOwner(UBApplication::mainWindow);
        mRecordingPalette->adjustSize();
        if (mRecordingPalette->isVisible())
            positionRecordingPalette(false);
    }
    updateRecordingAreaIndicator();

    if (pMode == UBApplicationController::Internet)
    {
        setSourceWidget(UBApplication::webController->controlView());
    }
    else
    {
        setSourceWidget(UBApplication::boardController->controlView());
    }
}


void UBPodcastController::applicationDesktopMode(bool displayed)
{
    mIsDesktopMode = displayed;
    if (mRecordingPalette)
        mRecordingPalette->refreshSource();
    if (mDesktopPenPassthroughAction)
        mDesktopPenPassthroughAction->setVisible(displayed);
    mReturnToBoardAction->setVisible(displayed);

    if (displayed)
    {
        setSourceWidget(UBApplication::displayManager->widget(ScreenRole::Desktop));

        // The main OpenBoard window is hidden in desktop mode.  Keep the
        // recorder as an independent, always-on-top tool window and make it
        // available immediately so recording can be started from the desktop.
        toggleRecordingPalette(true);
        mRecordingPalette->adjustSize();
        positionRecordingPalette(true);
        mRecordingPalette->setNativeOwner(
                UBApplication::applicationController->uninotesController()->drawingView());
    }

    else
    {
        mDesktopCapturePrepared = false;
        if (mRecordingPalette)
            mRecordingPalette->setNativeOwner(UBApplication::mainWindow);
        applicationMainModeChanged(UBApplication::applicationController->displayMode());
        if (mRecordingPalette && mRecordingPalette->isVisible())
            positionRecordingPalette(false);
    }

    if (mCameraPreview && mCameraPreview->isVisible())
        positionCameraPreview();
    updateCleanScreenRecording();
    updateRecordingAreaIndicator();
}

bool UBPodcastController::desktopPenPassthroughEnabled() const
{
    return mDesktopPenPassthroughAction && mDesktopPenPassthroughAction->isChecked();
}

void UBPodcastController::setDesktopPenPassthrough(bool enabled)
{
    if (!mIsDesktopMode || !mRecordingPalette || mApplicationIsClosing
            || mRecordingState != Stopped)
    {
        mDesktopPenPassthroughAction->setChecked(!enabled);
        return;
    }

    auto *drawingView = UBApplication::applicationController->uninotesController()->drawingView();
    if (enabled)
    {
        // A transparent brush is not an input policy. Remove the full-screen
        // annotation HWND from hit testing entirely. Detach the independent
        // recording controls first so hiding their native owner cannot hide them.
        drawingView->forcedTabletRelease();
        UBApplication::app()->setTabletCursorOverride(false);
        mRecordingPalette->setNativeOwner(nullptr);
        drawingView->hide();
    }
    else
    {
        drawingView->show();
        mRecordingPalette->setNativeOwner(drawingView);
    }
    updateRecordingAreaIndicator();
}


void UBPodcastController::webActiveWebPageChanged(WebView* pWebView)
{
    if(UBApplication::applicationController->displayMode() == UBApplicationController::Internet)
    {
        setSourceWidget(pWebView);
    }
}


void UBPodcastController::encodingStatus(const QString& pStatus)
{
    UBApplication::showMessage(pStatus, true);
}


void UBPodcastController::encodingError(const QString& message)
{
    // Queued notifications from an already-finished session must never stop a
    // later recording. Only the currently attached encoder owns this session.
    if (!mVideoEncoder || sender() != mVideoEncoder.data())
        return;

    reportRecordingFailure(message);
}


void UBPodcastController::reportRecordingFailure(const QString& message)
{
    if (mEncodingError.isEmpty())
        mEncodingError = message.isEmpty() ? tr("未知录制错误") : message;

    qWarning() << "Recording stopped after encoding failure:" << mEncodingError;
    if (mRecordingState == Recording || mRecordingState == Paused)
        stop();
}


void UBPodcastController::encodingFinished(bool ok)
{
    if (!mVideoEncoder || sender() != mVideoEncoder.data())
        return;

    UBAbstractVideoEncoder *finishedEncoder = mVideoEncoder;
    const QString workingFilePath = finishedEncoder->videoFileName();
    const QString error = mEncodingError.isEmpty()
            ? finishedEncoder->lastErrorMessage() : mEncodingError;
    // A Save As / error dialog runs a nested event loop. Detach the encoder
    // before opening it so stale signals and deferred deletion cannot be
    // confused with another recording.
    mVideoEncoder = nullptr;
    disconnect(finishedEncoder, nullptr, this, nullptr);
    finishedEncoder->deleteLater();
    stopRecordingTimers();
    if (mMonotonicTimer.isValid())
        mRecordingClock.stop(mMonotonicTimer.elapsed());
    setRecordingState(Stopping);

    const bool restartRequested = mRestartRequested;
    mRestartRequested = false;
    if (restartRequested && ok && mEncodingError.isEmpty())
    {
        // Deletion is deferred above. Start only on a later event-loop turn
        // after destruction, so old microphone/encoder resources cannot overlap.
        connect(finishedEncoder, &QObject::destroyed, this, [this, workingFilePath] {
            QTimer::singleShot(0, this, [this, workingFilePath] {
                completeRecordingRestart(workingFilePath);
            });
        });
        return;
    }

    // Automatic encoder failure/completion may bypass stop(). Ensure both
    // save and error dialogs remain usable, but never alter a successful
    // restart or tool state while the application is shutting down.
    if (!mApplicationIsClosing)
        restoreDesktopPointerAfterRecording(mIsDesktopMode);

    if (ok && mEncodingError.isEmpty())
    {
        const QString finalVideoFilePath = saveRecordingAs(workingFilePath);
        if (finalVideoFilePath.isEmpty())
        {
            QFile::remove(workingFilePath);
            UBApplication::showMessage(tr("The recording was discarded."), false);
        }
        else
        {
            mPodcastRecordingPath = QFileInfo(finalVideoFilePath).absolutePath();

            if (!mApplicationIsClosing)
            {
                QString location;

                if (mPodcastRecordingPath == QStandardPaths::writableLocation(QStandardPaths::DesktopLocation))
                    location = tr("on your desktop ...");
                else
                {
                    location = tr("in folder %1").arg(mPodcastRecordingPath);
                }

                UBApplication::showMessage(tr("Podcast created %1").arg(location), false);
            }
        }
    }
    else
    {
        const QString reason = error.isEmpty() ? tr("未知录制错误") : error;
        QString message = tr("录制遇到错误，已停止，避免继续生成画面不更新的视频。\n\n原因：%1").arg(reason);
        if (QFileInfo::exists(workingFilePath))
            message += tr("\n\n已保留录制文件，可能包含可恢复的内容：\n%1").arg(QDir::toNativeSeparators(workingFilePath));
        else
            message += tr("\n\n未生成可恢复的录制文件。");

        qWarning() << message;
        UBApplication::showMessage(message, false);
        if (!mApplicationIsClosing)
        {
            QMessageBox errorDialog(QMessageBox::Warning, tr("录制已停止"),
                    message, QMessageBox::Ok, UBApplication::mainWindow);
            errorDialog.setTextFormat(Qt::PlainText);
            execCenteredDialog(&errorDialog);
        }
    }

    mEncodingError.clear();
    setRecordingState(Stopped);
}


QString UBPodcastController::saveRecordingAs(const QString& temporaryFilePath)
{
    if (temporaryFilePath.isEmpty())
        return temporaryFilePath;

    const QFileInfo temporaryInfo(temporaryFilePath);
    QString suggestedPath = mSuggestedRecordingFilePath;
    if (suggestedPath.isEmpty())
    {
        suggestedPath = UBFileSystemUtils::nextAvailableFileName(
                QDir(mPodcastRecordingPath).filePath(
                        tr("讲题录制-%1.%2")
                                .arg(QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss"),
                                     temporaryInfo.suffix())), " ");
    }

    // The desktop annotation window is always on top. In desktop mode the
    // native picker must be owned by that visible window, not by the hidden
    // main window; otherwise existing ink can still sit above the picker and
    // intercept clicks even after the tool has switched back to the selector.
    // Elsewhere keep the main window as owner rather than the small palette.
    QWidget* dialogParent = UBApplication::mainWindow;
    if (mIsDesktopMode && !mApplicationIsClosing
            && UBApplication::applicationController)
    {
        auto *desktopController = UBApplication::applicationController->uninotesController();
        if (desktopController && desktopController->drawingView()
                && desktopController->drawingView()->isVisible())
            dialogParent = desktopController->drawingView();
    }
    QString destination;
    if (!mApplicationIsClosing)
    {
        while (destination.isEmpty())
        {
            QFileDialog saveDialog(dialogParent);
            // Prefer the Windows/system dialog. Do not force the app's light
            // widget layout, labels or geometry onto the native file picker.
            saveDialog.setOption(QFileDialog::DontUseNativeDialog, false);
            saveDialog.setObjectName(QStringLiteral("recordingSaveDialog"));
            saveDialog.setWindowTitle(tr("保存录制视频"));
            saveDialog.setAcceptMode(QFileDialog::AcceptSave);
            saveDialog.setFileMode(QFileDialog::AnyFile);
            saveDialog.setNameFilter(tr("MP4 视频 (*.mp4)"));
            saveDialog.setDefaultSuffix(QStringLiteral("mp4"));
            saveDialog.setDirectory(QFileInfo(suggestedPath).absolutePath());
            saveDialog.selectFile(QFileInfo(suggestedPath).fileName());

            if (saveDialog.exec() == QDialog::Accepted)
                destination = saveDialog.selectedFiles().value(0);

            if (!destination.isEmpty())
                break;

            QMessageBox discardDialog(QMessageBox::Question,
                    tr("放弃录制"),
                    tr("未保存的录制视频将会丢失。是否确认放弃本次录制？"),
                    QMessageBox::Yes | QMessageBox::No,
                    dialogParent);
            discardDialog.setDefaultButton(QMessageBox::No);
            const QMessageBox::StandardButton discard =
                    static_cast<QMessageBox::StandardButton>(
                            execCenteredDialog(&discardDialog));
            if (discard == QMessageBox::Yes)
                return QString();
        }
    }

    // Closing the application bypasses the Save As dialog. Keep the recording
    // under its unique suggested name so the shutdown path remains recoverable.
    if (destination.isEmpty())
        destination = UBFileSystemUtils::nextAvailableFileName(suggestedPath, " ");

    if (QFileInfo(destination).suffix().isEmpty())
        destination += ".mp4";

    destination = QDir::toNativeSeparators(destination);
    const QString source = QDir::toNativeSeparators(temporaryFilePath);
    if (QFileInfo(source).absoluteFilePath() == QFileInfo(destination).absoluteFilePath())
        return destination;

    // A destination that does not exist can usually be reached with a cheap
    // rename.  This keeps normal saves instant when the working file and the
    // selected folder are on the same volume.
    if (!QFile::exists(destination) && QFile::rename(source, destination))
        return destination;

    // QSaveFile writes to a sibling temporary file and only replaces the
    // destination during commit().  Therefore an existing lesson is retained
    // if a cross-volume copy, disk write, or final replacement fails.
    QFile sourceFile(source);
    QSaveFile destinationFile(destination);
    bool copySucceeded = sourceFile.open(QIODevice::ReadOnly)
            && destinationFile.open(QIODevice::WriteOnly);
    QByteArray buffer;
    while (copySucceeded && !sourceFile.atEnd())
    {
        buffer = sourceFile.read(4 * 1024 * 1024);
        if (buffer.isEmpty() && sourceFile.error() != QFileDevice::NoError)
        {
            copySucceeded = false;
            break;
        }

        if (!buffer.isEmpty() && destinationFile.write(buffer) != buffer.size())
            copySucceeded = false;
    }

    sourceFile.close();
    if (copySucceeded)
        copySucceeded = destinationFile.commit();
    else
        destinationFile.cancelWriting();

    if (copySucceeded)
    {
        QFile::remove(source);
        return destination;
    }

    const QString saveError = tr("无法将视频保存到所选位置。原有文件没有被修改，录制视频仍保存在：\n%1")
            .arg(source);
    qWarning() << saveError;
    UBApplication::showMessage(saveError, false);
    if (!mApplicationIsClosing)
    {
        QMessageBox saveErrorDialog(QMessageBox::Warning,
                tr("保存录制视频"), saveError, QMessageBox::Ok, dialogParent);
        saveErrorDialog.setTextFormat(Qt::PlainText);
        execCenteredDialog(&saveErrorDialog);
    }
    return source;
}


void UBPodcastController::sendLatestPixmapToEncoder()
{
    if (mVideoEncoder)
    {
        if (!mIsDesktopMode && mSourceScene && !refreshBoardCapture())
            return;

        // QWidget/QGraphicsScene rendering does not include the operating-system
        // cursor. Composite it onto a copy so it appears in the video without
        // leaving cursor trails in mLatestCapture.
        QImage frame = mLatestCapture.copy();
        const QPoint globalCursorPos = QCursor::pos();
        QPoint sourceCursorPos;

        if (mIsDesktopMode)
        {
            sourceCursorPos = globalCursorPos - currentDesktopCaptureRect().topLeft();
        }
        else if (mSourceWidget)
        {
            sourceCursorPos = mSourceWidget->mapFromGlobal(globalCursorPos);
        }

        const QSize sourceSize = mIsDesktopMode
                ? currentDesktopCaptureRect().size()
                : (mSourceWidget ? mSourceWidget->size() : QSize());

        if (QRect(QPoint(0, 0), sourceSize).contains(sourceCursorPos))
        {
            QWidget* cursorWidget = QApplication::widgetAt(globalCursorPos);
            QCursor cursor = QApplication::overrideCursor()
                    ? *QApplication::overrideCursor()
                    : (cursorWidget ? cursorWidget->cursor() : QCursor(Qt::ArrowCursor));

            if (cursor.shape() != Qt::BlankCursor)
            {
                QPainter cursorPainter(&frame);
                cursorPainter.setRenderHint(QPainter::Antialiasing, true);
                cursorPainter.setRenderHint(QPainter::SmoothPixmapTransform, true);
                cursorPainter.setTransform(mViewToVideoTransform);

                const QPixmap cursorPixmap = cursor.pixmap();
                if (!cursorPixmap.isNull())
                {
                    cursorPainter.drawPixmap(sourceCursorPos - cursor.hotSpot(), cursorPixmap);
                }
                else
                {
                    // Native system cursors do not expose a pixmap in Qt. Draw a
                    // familiar high-contrast arrow as a portable fallback.
                    QPolygon arrow;
                    arrow << sourceCursorPos
                          << sourceCursorPos + QPoint(0, 22)
                          << sourceCursorPos + QPoint(6, 16)
                          << sourceCursorPos + QPoint(11, 27)
                          << sourceCursorPos + QPoint(16, 25)
                          << sourceCursorPos + QPoint(11, 14)
                          << sourceCursorPos + QPoint(20, 14);
                    cursorPainter.setPen(QPen(Qt::black, 2));
                    cursorPainter.setBrush(Qt::white);
                    cursorPainter.drawPolygon(arrow);
                }
            }
        }

        compositeCameraPreview(frame);
        mVideoEncoder->newPixmap(frame, elapsedRecordingMs());
    }

    mEmptyChapter = false;
}

void UBPodcastController::timerEvent(QTimerEvent *event)
{
    if (mRecordingState == Recording)
    {
        if (event->timerId() == mScreenGrabingTimerEventID)
        {
            if (mSourceScene && !mIsDesktopMode)
                sendLatestPixmapToEncoder();
            else
                processScreenGrabingTimerEvent();
        }
        else if (event->timerId() == mRecordingProgressTimerEventID)
        {
            emit recordingProgressChanged(elapsedRecordingMs());
        }
    }
}

void UBPodcastController::processScreenGrabingTimerEvent()
{
    if (mRecordingState != Recording)
        return;

    QPixmap widgetContent;

    if (mIsDesktopMode)
    {
        // A captured application window can be moved while recording. Follow
        // its current top-right corner so the visible and encoded previews
        // remain aligned.
        if (mCameraPreview && mCameraPreview->isVisible())
            positionCameraPreview();

        widgetContent = grabDesktopCapture();
        if (widgetContent.isNull())
        {
            captureFrameUnavailable();
            return;
        }
    }
    else
    {
        if (!mSourceWidget || mSourceWidget->size().isEmpty())
        {
            captureFrameUnavailable();
            return;
        }
        // render web view
        widgetContent = QPixmap(mSourceWidget->size());
        if (widgetContent.isNull())
        {
            captureFrameUnavailable();
            return;
        }
        QPainter p(&widgetContent);
        mSourceWidget->render(&p);
    }

    mCaptureFailureStartedAt = -1;
    QPainter p(&mLatestCapture);

    if (!mInitialized)
    {
        mLatestCapture.fill(sBackgroundColor);
        mInitialized = true;
    }

    QRectF targetRect = mViewToVideoTransform.mapRect(QRectF(0, 0, widgetContent.width(), widgetContent.height()));

    p.setRenderHints(QPainter::Antialiasing);
    p.setRenderHints(QPainter::SmoothPixmapTransform);
    p.drawPixmap(targetRect.left(), targetRect.top(), widgetContent.scaled(targetRect.width(), targetRect.height(),  Qt::KeepAspectRatio, Qt::SmoothTransformation));

    p.end();
    sendLatestPixmapToEncoder();
}


void UBPodcastController::captureFrameUnavailable()
{
    const qint64 now = mMonotonicTimer.elapsed();
    if (mCaptureFailureStartedAt < 0)
    {
        mCaptureFailureStartedAt = now;
        qWarning() << "Recording frame could not be captured; waiting for source recovery";
    }
    else if (now - mCaptureFailureStartedAt >= 3000)
    {
        reportRecordingFailure(tr("连续 3 秒无法获取录制画面。请检查录制窗口是否已关闭或最小化。"));
    }
}


QStringList UBPodcastController::audioRecordingDevices()
{
    // The FFmpeg encoder records through Qt Multimedia on every supported
    // platform. Enumerating through the same API ensures that a selected name
    // can be resolved by the encoder instead of silently falling back to the
    // default microphone on Windows.
    return UBMicrophoneInput::availableDevicesNames();
}

QStringList UBPodcastController::audioOutputDevices() const
{
#ifdef Q_OS_WIN
    return UBWindowsAudioInput::outputDevices();
#else
    QStringList devices;
    for (const QAudioDevice &device : QMediaDevices::audioOutputs())
    {
        if (!device.description().isEmpty()
                && !devices.contains(device.description()))
        {
            devices << device.description();
        }
    }
    return devices;
#endif
}

QStringList UBPodcastController::cameraDevices() const
{
    QStringList devices;
    for (const QCameraDevice &device : QMediaDevices::videoInputs())
    {
        if (!device.description().isEmpty()
                && !devices.contains(device.description()))
        {
            devices << device.description();
        }
    }
    return devices;
}

QString UBPodcastController::selectedAudioInputDevice() const
{
    const auto mode = audioSourceMode();
    return mode == MicrophoneOnly || mode == MicrophoneAndSystem
            ? configuredAudioInputDevice() : QStringLiteral("None");
}

QString UBPodcastController::selectedAudioOutputDevice() const
{
#ifndef Q_OS_WIN
    return QStringLiteral("None");
#else
    const auto mode = audioSourceMode();
    return mode == SystemOnly || mode == MicrophoneAndSystem
            ? configuredAudioOutputDevice() : QStringLiteral("None");
#endif
}

QString UBPodcastController::configuredAudioInputDevice() const
{
    const QString name = UBSettings::settings()->podcastAudioRecordingDevice->get().toString();
    return name.isEmpty() || name == QStringLiteral("None") ? QStringLiteral("Default") : name;
}

QString UBPodcastController::configuredAudioOutputDevice() const
{
    const QString name = UBSettings::settings()->podcastAudioOutputDevice->get().toString();
    return name.isEmpty() || name == QStringLiteral("None") ? QStringLiteral("Default") : name;
}

UBPodcastController::AudioSourceMode UBPodcastController::audioSourceMode() const
{
    const int saved = UBSettings::settings()->podcastAudioSourceMode->get().toInt();
    if (saved >= MicrophoneOnly && saved <= NoAudio)
        return static_cast<AudioSourceMode>(saved);
    // Migrate the previous independent switches without turning on a source
    // that the user had muted. Device preferences are never overwritten.
    const bool microphone = UBSettings::settings()->podcastAudioRecordingDevice->get().toString() != QStringLiteral("None");
#ifdef Q_OS_WIN
    const bool system = UBSettings::settings()->podcastSystemAudioEnabled->get().toBool();
#else
    const bool system = false;
#endif
    return microphone ? (system ? MicrophoneAndSystem : MicrophoneOnly)
                      : (system ? SystemOnly : NoAudio);
}

void UBPodcastController::selectAudioSourceMode(AudioSourceMode mode)
{
    if (mode >= MicrophoneOnly && mode <= NoAudio)
        UBSettings::settings()->podcastAudioSourceMode->set(static_cast<int>(mode));
    if (mRecordingPalette)
        mRecordingPalette->refreshSource();
}

QString UBPodcastController::selectedCameraDevice() const
{
    return UBSettings::settings()->podcastCameraDevice->get().toString();
}

void UBPodcastController::selectAudioInputDevice(const QString &deviceName)
{
    // Freeze the current source mode before updating a legacy device setting.
    selectAudioSourceMode(audioSourceMode());
    UBSettings::settings()->podcastAudioRecordingDevice->set(
            deviceName.isEmpty() ? QStringLiteral("Default") : deviceName);
    if (mRecordingPalette)
        mRecordingPalette->refreshSource();
}

void UBPodcastController::selectAudioOutputDevice(const QString &deviceName)
{
    selectAudioSourceMode(audioSourceMode());
    UBSettings::settings()->podcastAudioOutputDevice->set(
            deviceName.isEmpty() ? QStringLiteral("Default") : deviceName);
    if (mRecordingPalette)
        mRecordingPalette->refreshSource();
}

void UBPodcastController::selectCameraDevice(const QString &deviceName)
{
    const QString selection = deviceName.isEmpty()
            ? QStringLiteral("Default") : deviceName;
    UBSettings::settings()->podcastCameraDevice->set(selection);

    if (mCameraPreview)
    {
        mCameraPreview->setCameraDeviceName(selection == QStringLiteral("Default")
                ? QString() : selection);
    }
}


void UBPodcastController::recordToggled(bool record)
{
    if (mStarting || mApplicationIsClosing || mRecordingState == Stopping)
        return;
    if (mRecordingState == Stopped && record)
        start();
    else if (mRecordingState == Recording || mRecordingState == Paused)
        stop();
}

void UBPodcastController::pauseToggled(bool paused)
{
    if ((mRecordingState == Recording) && paused)
        pause();
    else
        unpause();
}


bool UBPodcastController::needsRecordingControls() const
{
    return mRecordingState == Recording || mRecordingState == Paused;
}

void UBPodcastController::scheduleOverlayUpdate()
{
    if (mApplicationIsClosing || !mRecordingPalette || mOverlayUpdatePending)
        return;
    mOverlayUpdatePending = true;
    QTimer::singleShot(0, this, [this] {
        mOverlayUpdatePending = false;
        if (mApplicationIsClosing || !mRecordingPalette)
            return;
        if (!mIsDesktopMode && (!UBApplication::mainWindow->isVisible()
                || UBApplication::mainWindow->isMinimized()))
            return;
        if (mCameraPreview && mCameraPreview->isVisible())
            positionCameraPreview();
        if (needsRecordingControls() && !QApplication::activeModalWidget()
                && (!mRecordingPalette->isVisible() || mRecordingPalette->isMinimized()))
            toggleRecordingPalette(true);
        else if (!mIsDesktopMode && mRecordingPalette->isVisible())
            positionRecordingPalette(false);
    });
}

void UBPodcastController::toggleRecordingPalette(bool visible)
{
    if (mApplicationIsClosing)
        return;
    // The toolbar switches visibility, not the encoder. While busy it must
    // recall the controls rather than take away the only Stop button.
    visible = visible || mRecordingState != Stopped || mStarting;
    UBApplication::mainWindow->actionPodcast->setChecked(visible);
    if (!visible && !mRecordingPalette)
        return;
    if(!mRecordingPalette)
    {
        // A parentless UBFloatingPalette is a frameless, always-on-top tool
        // window.  This is intentional: the main window is hidden while the
        // desktop annotation layer is active.
        mRecordingPalette = new UBPodcastRecordingPalette(0);
        UBApplication::mainWindow->installEventFilter(this);
        connect(mRecordingPalette, &UBFloatingPalette::moving, mRecordingPalette, [this] {
            if (!mIsDesktopMode) {
                mBoardPaletteMoved = true;
                mBoardPaletteOffset = UBApplication::boardController->controlView()
                        ->mapFromGlobal(mRecordingPalette->pos());
                positionRecordingPalette(false);
            }
        });
        connect(UBApplication::boardController->controlView(), &UBBoardView::resized,
                this, &UBPodcastController::scheduleOverlayUpdate);

        // The palette is top-level and therefore is not owned by the main
        // window.  Delete it while the main-window actions it references are
        // still alive, and clear the pointer before this controller is later
        // destroyed by the static-memory cleaner.
        connect(UBApplication::mainWindow, &QObject::destroyed, this, [this]() {
            mApplicationIsClosing = true;
            delete mCameraPreview;
            mCameraPreview = 0;
            delete mRecordingAreaIndicator;
            mRecordingAreaIndicator = 0;
            delete mRecordingPalette;
            mRecordingPalette = 0;
        });

        mRecordingPalette->adjustSizeAndPosition();
        mRecordingPalette->setCustomPosition(true);
        positionRecordingPalette(mIsDesktopMode);

        connect(this, SIGNAL(recordingStateChanged(UBPodcastController::RecordingState))
                , mRecordingPalette, SLOT(recordingStateChanged(UBPodcastController::RecordingState)));
        connect(this, SIGNAL(recordingProgressChanged(qint64))
                , mRecordingPalette, SLOT(recordingProgressChanged(qint64)));
        connect(mRecordingPalette, &UBPodcastRecordingPalette::cameraToggled,
                this, &UBPodcastController::cameraToggled);
        connect(mRecordingPalette, &UBPodcastRecordingPalette::restartRequested,
                this, &UBPodcastController::restart);
        connect(mRecordingPalette, &UBPodcastRecordingPalette::visibilityChanged,
                this, [this](bool shown) {
            if (mApplicationIsClosing) return;
            if (!shown && needsRecordingControls())
                scheduleOverlayUpdate();
            else if (mRecordingState == Stopped && !UBApplication::mainWindow->isMinimized())
                UBApplication::mainWindow->actionPodcast->setChecked(shown);
            updateRecordingAreaIndicator();
        });
    }

    if (visible) {
        if (!mIsDesktopMode)
            positionRecordingPalette(false);
        else {
            auto *screen = QGuiApplication::screenAt(mRecordingPalette->geometry().center());
            if (!screen || !screen->availableGeometry().contains(mRecordingPalette->geometry()))
                positionRecordingPalette(true);
        }
        mRecordingPalette->reveal();
    } else {
        // This branch is only reached for an explicit idle dismissal.
        // Temporary hides, saving, pausing and switching windows leave the
        // preview attached. Never leave an idle camera without its switch.
        if (mCameraPreview)
            cameraToggled(false);
        mRecordingPalette->hide();
    }
    updateRecordingAreaIndicator();
}

void UBPodcastController::updateRecordingAreaIndicator()
{
    const bool active = mRecordingState == Recording || mRecordingState == Paused
            || mRecordingState == Stopping;
    const bool visible = !mApplicationIsClosing && mIsDesktopMode && mDesktopCaptureMode == AreaCapture
            && (mDesktopCapturePrepared || active) && mDesktopCaptureRect.isValid()
            && (active || (mRecordingPalette && mRecordingPalette->isVisible()));
    if (!visible)
    {
        if (mRecordingAreaIndicator) mRecordingAreaIndicator->hide();
        return;
    }
    if (!mRecordingAreaIndicator)
        mRecordingAreaIndicator = new RecordingAreaIndicator;
    static_cast<RecordingAreaIndicator *>(mRecordingAreaIndicator)->setCaptureRect(mDesktopCaptureRect);
    mRecordingAreaIndicator->show();
    mRecordingAreaIndicator->raise();
}

void UBPodcastController::positionRecordingPalette(bool desktopMode)
{
    if (!mRecordingPalette)
        return;

    if (desktopMode)
    {
        QScreen *screen = QGuiApplication::screenAt(QCursor::pos());
        if (!screen)
            screen = QGuiApplication::primaryScreen();
        if (!screen)
            return;

        const QRect available = screen->availableGeometry();
        const int left = available.center().x() - mRecordingPalette->width() / 2;
        const int top = available.bottom() - mRecordingPalette->height() - 28;
        mRecordingPalette->move(left, top);
        return;
    }

    QWidget *controlView = UBApplication::boardController->controlView();
    // Leave the bottom-right zoom hot spot and the page controls usable even
    // when the window has less than one palette width beside the page count.
    const int width = mRecordingPalette->width();
    const int margin = 16;
    const int rightmost = controlView->width() - width - 108;
    const int afterPages = controlView->width() / 2 + 148;
    const bool oneRow = afterPages <= rightmost;
    const int left = oneRow ? qBound(afterPages, controlView->width() * 3 / 4 - width / 2, rightmost)
                            : qMax(0, controlView->width() - width - margin);
    const int top = qMax(0, controlView->height() - mRecordingPalette->height() -
            (oneRow ? margin : (controlView->width() < 512 ? 132 : 76)));
    const QRect board(controlView->mapToGlobal(QPoint()), controlView->size());
    QRect safe = board;
    QScreen *screen = QGuiApplication::screenAt(board.center());
    if (!screen) screen = controlView->screen();
    if (screen) {
        const auto available = screen->availableGeometry();
        safe &= available;
        if (safe.width() < width || safe.height() < mRecordingPalette->height())
            safe = available;
    }
    const auto requested = board.topLeft() + (mBoardPaletteMoved ? mBoardPaletteOffset : QPoint(left, top));
    const int maxX = qMax(safe.left(), safe.right() - width + 1);
    const int maxY = qMax(safe.top(), safe.bottom() - mRecordingPalette->height() + 1);
    mRecordingPalette->move(qBound(safe.left(), requested.x(), maxX),
                            qBound(safe.top(), requested.y(), maxY));
}


void UBPodcastController::setRecordingState(RecordingState pRecordingState)
{
    if(mRecordingState != pRecordingState)
    {
        mRecordingState = pRecordingState;
        emit recordingStateChanged(mRecordingState);
        if (!mApplicationIsClosing && (needsRecordingControls()
                || (mRecordingState == Stopped && mRecordingPalette
                    && UBApplication::mainWindow->actionPodcast->isChecked())))
            toggleRecordingPalette(true);
        updateCleanScreenRecording();
        updateRecordingAreaIndicator();
    }
}

bool UBPodcastController::prepareCleanScreenRecording()
{
    return mCleanScreenRecording->prepare()
            && mCleanScreenRecording->excludeControls(cleanScreenControls());
}

void UBPodcastController::updateCleanScreenRecording()
{
    if (mRecordingState == Stopped || mRecordingState == Stopping)
    {
        mCleanScreenRecording->finish();
        return;
    }
    // Exclusions stay installed while paused; controls remain visible throughout.
    if (mRecordingState == Paused) return;
    if (!mIsDesktopMode || mDesktopCaptureMode != FullScreenCapture) return;
    if (!prepareCleanScreenRecording())
    {
        pause();
        UBApplication::showMessage(tr("录制已暂停：%1").arg(mCleanScreenRecording->lastError()), false);
    }
}

QList<QWidget *> UBPodcastController::cleanScreenControls() const
{
    QWidget *desktop = UBApplication::applicationController->uninotesController()->drawingView();
    // Desktop tools are child widgets in the transparent drawing window.
    // Exclude that native surface, then composite just its annotation scene.
    QList<QWidget *> controls { desktop, mRecordingPalette, mCameraPreview };
    for (QWidget *widget : desktop->findChildren<QWidget *>())
        if (widget->isWindow()) controls.append(widget);
    for (QWidget *widget : QApplication::topLevelWidgets())
        if (widget != UBApplication::mainWindow &&
                (desktop->isAncestorOf(widget) || widget->inherits("UBFloatingPalette")
                    || widget->inherits("UBDockPalette")))
            controls.append(widget);
    return controls;
}


QList<QAction*> UBPodcastController::audioRecordingDevicesActions()
{
    if (mAudioInputDevicesActions.length() == 0)
    {
        QString settingsDevice = UBSettings::settings()->podcastAudioRecordingDevice->get().toString();

        mDefaultAudioInputDeviceAction = new QAction(QStringLiteral("默认麦克风"), this);
        mDefaultAudioInputDeviceAction->setData(QStringLiteral("Default"));
        QAction *checkedAction = mDefaultAudioInputDeviceAction;

        mNoAudioInputDeviceAction = new QAction(QStringLiteral("不使用麦克风"), this);
        mNoAudioInputDeviceAction->setData(QStringLiteral("None"));

        if (settingsDevice == "None")
            checkedAction = mNoAudioInputDeviceAction;

        mAudioInputDevicesActions << mNoAudioInputDeviceAction;
        mAudioInputDevicesActions << mDefaultAudioInputDeviceAction;

        foreach(QString audioDevice, audioRecordingDevices())
        {
            QAction* act = new QAction(audioDevice, this);
            act->setData(audioDevice);
            act->setCheckable(true);
            mAudioInputDevicesActions << act;
            if (settingsDevice == audioDevice)
                checkedAction = act;
        }

        QActionGroup* audioInputActionGroup = new QActionGroup(this);
        audioInputActionGroup->setExclusive(true);

        foreach(QAction* action, mAudioInputDevicesActions)
        {
            audioInputActionGroup->addAction(action);
            action->setCheckable(true);
        }
        checkedAction->setChecked(true);

        connect(audioInputActionGroup, SIGNAL(triggered(QAction*)), this, SLOT(groupActionTriggered(QAction*)));
    }

    return mAudioInputDevicesActions;

}


QList<QAction*> UBPodcastController::videoSizeActions()
{
    if (mVideoSizesActions.length() == 0)
    {
        mSmallVideoSizeAction = new QAction(
                QStringLiteral("流畅（最高 640×480）"), this);
        mMediumVideoSizeAction = new QAction(
                QStringLiteral("标准（最高 1024×768）"), this);
        mFullVideoSizeAction = new QAction(
                QStringLiteral("高清（原始分辨率）"), this);

        mVideoSizesActions << mSmallVideoSizeAction;
        mVideoSizesActions << mMediumVideoSizeAction;
        mVideoSizesActions << mFullVideoSizeAction;

        QActionGroup* videoSizeActionGroup = new QActionGroup(this);
        videoSizeActionGroup->setExclusive(true);

        foreach(QAction* videoSizeAction, mVideoSizesActions)
        {
            videoSizeAction->setCheckable(true);
            videoSizeActionGroup->addAction(videoSizeAction);
        }

        QString videoSize = UBSettings::settings()->podcastVideoSize->get().toString();

        if (videoSize == "Small")
            mSmallVideoSizeAction->setChecked(true);
        else if (videoSize == "Full")
            mFullVideoSizeAction->setChecked(true);
        else
            mMediumVideoSizeAction->setChecked(true);

        connect(videoSizeActionGroup, SIGNAL(triggered(QAction*)), this, SLOT(groupActionTriggered(QAction*)));
    }

    return mVideoSizesActions;
}

QRect UBPodcastController::cameraPreviewSourceRect() const
{
    if (mIsDesktopMode)
    {
        if (mDesktopCapturePrepared && !currentDesktopCaptureRect().isEmpty())
            return currentDesktopCaptureRect();

        QScreen *screen = QGuiApplication::screenAt(QCursor::pos());
        if (!screen)
            screen = UBApplication::displayManager->screen(ScreenRole::Desktop);
        if (!screen)
            screen = QGuiApplication::primaryScreen();
        return screen ? screen->availableGeometry() : QRect();
    }

    if (mSourceWidget)
        return QRect(mSourceWidget->mapToGlobal(QPoint(0, 0)),
                mSourceWidget->size());

    return UBApplication::mainWindow
            ? UBApplication::mainWindow->geometry() : QRect();
}

int UBPodcastController::cameraWidthPercent() const
{
    return qBound(8, UBSettings::settings()->value(QStringLiteral("Podcast/CameraWidthPercent"), 16).toInt(), 65);
}

void UBPodcastController::setCameraWidthPercent(int percent)
{
    percent = qBound(8, percent, 65);
    UBSettings::settings()->setValue(QStringLiteral("Podcast/CameraWidthPercent"), percent);
    if (mCameraPreview)
        mCameraPreview->setWidthPercent(percent);
}

void UBPodcastController::positionCameraPreview()
{
    if (!mCameraPreview)
        return;

    const QRect sourceRect = cameraPreviewSourceRect();
    if (sourceRect.isEmpty())
        return;

    mCameraPreview->setInteractionBounds(sourceRect);
}
void UBPodcastController::cameraToggled(bool enabled)
{
    if (!mRecordingPalette)
        return;

    if (!mCameraPreview)
    {
        mCameraPreview = new UBCameraPreviewWindow(nullptr);
        mCameraPreview->installEventFilter(this);
        mCameraPreview->setWidthPercent(cameraWidthPercent());
        connect(mCameraPreview, &UBCameraPreviewWindow::widthPercentChanged, this, [](int percent) {
            UBSettings::settings()->setValue(QStringLiteral("Podcast/CameraWidthPercent"), percent);
        });
        connect(mCameraPreview, &UBCameraPreviewWindow::cameraUnavailable,
                this, [this](const QString &message) {
            if (mRecordingPalette)
                mRecordingPalette->setCameraChecked(false);
            QMessageBox::warning(mRecordingPalette,
                    QStringLiteral("摄像头"), message);
        });
    }

    if (!enabled)
    {
        mCameraPreview->stopCamera();
        mRecordingPalette->setCameraChecked(false);
        return;
    }

    const QString selectedDevice = selectedCameraDevice();
    mCameraPreview->setCameraDeviceName(
            selectedDevice == QStringLiteral("Default")
                    ? QString() : selectedDevice);
    positionCameraPreview();
    const bool started = mCameraPreview->startCamera();
    mRecordingPalette->setCameraChecked(started);
    if (started && mRecordingPalette->isVisible())
        mRecordingPalette->reveal();
}

void UBPodcastController::compositeCameraPreview(QImage &frame)
{
    // Full-screen capture excludes the native preview HWND along with the
    // controls. Add only its live image to this frame, never to mLatestCapture:
    // moving or turning off the camera must reveal the clean desktop underneath.
    if (!mCameraPreview || !mCameraPreview->isVisible()
            || !mCameraPreview->hasFrame() || frame.isNull())
    {
        return;
    }

    const QRect sourceRect = cameraPreviewSourceRect();
    if (sourceRect.isEmpty())
        return;

    const QRect previewGlobalRect(mCameraPreview->pos(), mCameraPreview->size());
    if (!sourceRect.intersects(previewGlobalRect))
        return;

    const QRect previewInSource = previewGlobalRect.translated(
            -sourceRect.topLeft());
    QPainter painter(&frame);
    painter.setTransform(mViewToVideoTransform);
    painter.setClipRect(QRectF(QPointF(), sourceRect.size()));
    mCameraPreview->paintFrame(painter, previewInSource);
}
QList<QAction*> UBPodcastController::desktopCaptureModeActions()
{
    if (mDesktopCaptureModeActions.isEmpty())
    {
        mFullScreenCaptureAction = new QAction(QStringLiteral("全屏"), this);
        mAreaCaptureAction = new QAction(QStringLiteral("选区"), this);
        mApplicationWindowCaptureAction = new QAction(QStringLiteral("窗口"), this);

        mFullScreenCaptureAction->setData(static_cast<int>(FullScreenCapture));
        mAreaCaptureAction->setData(static_cast<int>(AreaCapture));
        mApplicationWindowCaptureAction->setData(static_cast<int>(ApplicationWindowCapture));

        mDesktopCaptureModeActions << mFullScreenCaptureAction
                                   << mAreaCaptureAction
                                   << mApplicationWindowCaptureAction;

        QActionGroup *captureModeGroup = new QActionGroup(this);
        captureModeGroup->setExclusive(true);
        foreach (QAction *captureAction, mDesktopCaptureModeActions)
        {
            captureAction->setCheckable(true);
            captureModeGroup->addAction(captureAction);
        }
        mFullScreenCaptureAction->setChecked(true);

        connect(captureModeGroup, SIGNAL(triggered(QAction*)),
                this, SLOT(desktopCaptureModeTriggered(QAction*)));
    }

    return mDesktopCaptureModeActions;
}

void UBPodcastController::desktopCaptureModeTriggered(QAction *action)
{
    if (!action)
        return;

    setDesktopCaptureMode(
            static_cast<DesktopCaptureMode>(action->data().toInt()));
}

QString UBPodcastController::captureSourceLabel() const
{
    if (!mIsDesktopMode)
        return QStringLiteral("白板");
    if (mDesktopCaptureMode == ApplicationWindowCapture)
        return QStringLiteral("窗口");
    return mDesktopCaptureMode == AreaCapture ? QStringLiteral("选区") : QStringLiteral("全屏");
}

void UBPodcastController::setDesktopCaptureMode(DesktopCaptureMode mode)
{
    mDesktopCaptureMode = mode;
    if (mRecordingPalette)
        mRecordingPalette->refreshSource();
    mDesktopCapturePrepared = false;

    updateRecordingAreaIndicator();

    foreach (QAction *captureAction, desktopCaptureModeActions())
    {
        const bool selected = captureAction->data().toInt()
                == static_cast<int>(mode);
        if (captureAction->isChecked() != selected)
        {
            QSignalBlocker blocker(captureAction);
            captureAction->setChecked(selected);
        }
    }
}

bool UBPodcastController::prepareDesktopCapture()
{
    mDesktopCapturePrepared = false;
    updateRecordingAreaIndicator();
    mDesktopCaptureWindowId = 0;
    mDesktopCaptureWindowTitle.clear();

    QScreen *desktopScreen = UBApplication::displayManager->screen(ScreenRole::Desktop);
    if (!desktopScreen)
    {
        QMessageBox::warning(mRecordingPalette, QStringLiteral("屏幕录制"),
                QStringLiteral("没有找到可录制的屏幕。"));
        return false;
    }

    if (mDesktopCaptureMode == FullScreenCapture)
    {
        mDesktopCaptureRect = desktopScreen->geometry();
        mDesktopCapturePrepared = true;
        updateRecordingAreaIndicator();
        return true;
    }

    if (mDesktopCaptureMode == AreaCapture)
    {
        const QPixmap screenPixmap = UBApplication::displayManager->grab(ScreenRole::Desktop);
        if (screenPixmap.isNull())
        {
            QMessageBox::warning(mRecordingPalette, QStringLiteral("选区录制"),
                    QStringLiteral("无法获取屏幕画面，请重试。"));
            return false;
        }

        UBCustomCaptureWindow captureWindow(nullptr);
        if (captureWindow.execute(screenPixmap) != QDialog::Accepted)
            return false;

        const QRect selectedRect = captureWindow.selectedRect();
        if (selectedRect.width() < 16 || selectedRect.height() < 16)
            return false;

        mDesktopCaptureRect = QRect(desktopScreen->geometry().topLeft()
                + selectedRect.topLeft(), selectedRect.size());
        mDesktopCapturePrepared = true;
        updateRecordingAreaIndicator();
        return true;
    }

#ifdef Q_OS_WIN
    for (;;)
    {
        bool useList = false;
        HWND window = pickCaptureWindow(mRecordingPalette, useList);
        if (useList)
        {
            const auto windows = availableCaptureWindows();
            if (windows.isEmpty())
            {
                QMessageBox::information(mRecordingPalette, QStringLiteral("应用窗口录制"),
                        QStringLiteral("没有找到可选窗口。请恢复目标窗口，或改用选区录制。"));
                return false;
            }
            QStringList labels;
            for (const auto &entry : windows)
                labels << QStringLiteral("%1. %2（%3 × %4）").arg(labels.size()+1).arg(entry.title)
                        .arg(entry.geometry.width()).arg(entry.geometry.height());
            bool accepted = false;
            const auto selected = QInputDialog::getItem(mRecordingPalette,
                    QStringLiteral("从列表选择窗口"), QStringLiteral("请选择要录制的窗口："),
                    labels, 0, false, &accepted, Qt::Dialog | Qt::WindowStaysOnTopHint);
            const int index = labels.indexOf(selected);
            if (!accepted || index < 0)
                return false;
            window = windows.at(index).handle;
        }
        if (!window)
            return false;
        DWORD pid = 0;
        RECT nativeRect = {};
        if (captureWindowRect(window, nativeRect, &pid))
        {
            const auto previewResult = previewCaptureWindow(mRecordingPalette, window, pid);
            if (previewResult == PreviewResult::Cancelled)
                return false;
            if (previewResult == PreviewResult::Retry)
                continue;
            DWORD currentPid = 0;
            if (captureWindowRect(window, nativeRect, &currentPid) && currentPid == pid)
            {
                const auto id = reinterpret_cast<quintptr>(window);
                const QRect geometry = nativeWindowGeometry(id);
                if (!geometry.isEmpty())
                {
                    mDesktopCaptureWindowId = id;
                    mDesktopCaptureWindowTitle = captureWindowTitle(window);
                    mDesktopCaptureRect = geometry;
                    mDesktopCapturePrepared = true;
                    return true;
                }
            }
        }
        QMessageBox::information(mRecordingPalette, QStringLiteral("应用窗口录制"),
                QStringLiteral("目标窗口已关闭、最小化或不可用，请重新选择。"));
    }
#else
    QMessageBox::information(mRecordingPalette, QStringLiteral("应用窗口录制"),
            QStringLiteral("当前系统暂不支持应用窗口录制，请使用全屏或选区录制。"));
    return false;
#endif
}

QRect UBPodcastController::currentDesktopCaptureRect() const
{
#ifdef Q_OS_WIN
    if (mDesktopCaptureMode == ApplicationWindowCapture && mDesktopCaptureWindowId)
    {
        const QRect currentGeometry = nativeWindowGeometry(mDesktopCaptureWindowId);
        if (!currentGeometry.isEmpty())
            return currentGeometry;
    }
#endif
    return mDesktopCaptureRect;
}

QPixmap UBPodcastController::grabDesktopCapture() const
{
#ifdef Q_OS_WIN
    if (mDesktopCaptureMode == ApplicationWindowCapture && mDesktopCaptureWindowId)
    {
        HWND window = reinterpret_cast<HWND>(mDesktopCaptureWindowId);
        if (!IsWindow(window) || IsIconic(window))
            return QPixmap();

        const QRect windowRect = currentDesktopCaptureRect();
        QScreen *screen = QGuiApplication::screenAt(windowRect.center());
        if (!screen)
            screen = QGuiApplication::primaryScreen();
        if (!screen)
            return QPixmap();

        // PrintWindow asks the target HWND to render into an off-screen GDI
        // bitmap.  Unlike QScreen::grabWindow(), this does not copy pixels
        // from the target's on-screen rectangle, so overlapping windows and
        // desktop content cannot leak into the recording.
        QPixmap windowContent = captureNativeWindow(window);
        if (windowContent.isNull())
            return QPixmap();

        windowContent.setDevicePixelRatio(screen->devicePixelRatio());

        // Desktop ink lives in OpenBoard's transparent top-level window and
        // is therefore not part of the target application's native surface.
        // Render just that annotation layer over the captured window.
        UBDesktopAnnotationController *desktopController =
                UBApplication::applicationController->uninotesController();
        if (desktopController && !desktopPenPassthroughEnabled())
        {
            const QPixmap annotations = desktopController->grabAnnotations(
                    windowRect, windowContent.devicePixelRatio());
            if (!annotations.isNull())
            {
                QPainter painter(&windowContent);
                painter.drawPixmap(QPointF(0, 0), annotations);
            }
        }
        return windowContent;
    }
#endif
    if (mDesktopCaptureMode == FullScreenCapture && !mCleanScreenRecording->captureReady())
        return QPixmap(); // Never encode a frame with unexcluded control windows.

    QPixmap desktopContent = UBApplication::displayManager->grabGlobal(currentDesktopCaptureRect());
    if (!desktopContent.isNull() && mDesktopCaptureMode == FullScreenCapture
            && !desktopPenPassthroughEnabled())
    {
        // The OS exclusion removes the entire transparent desktop HWND, which
        // contains both controls and ink. Restore only ink, never child widgets.
        auto *desktopController = UBApplication::applicationController->uninotesController();
        const QPixmap annotations = desktopController->grabAnnotations(
                currentDesktopCaptureRect(), desktopContent.devicePixelRatio());
        if (!annotations.isNull())
        {
            QPainter painter(&desktopContent);
            painter.drawPixmap(QPointF(0, 0), annotations);
        }
    }
    return desktopContent;
}
