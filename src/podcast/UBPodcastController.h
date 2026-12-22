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




#ifndef UBPODCASTCONTROLLER_H_
#define UBPODCASTCONTROLLER_H_

#include <QtGui>

#include "UBAbstractVideoEncoder.h"
#include "UBRecordingClock.h"
#include <QElapsedTimer>

#include "core/UBApplicationController.h"

class UBGraphicsScene;
class WebView;
class UBPodcastRecordingPalette;
class UBCameraPreviewWindow;
class UBCleanScreenRecording;


class UBPodcastController : public QObject
{
    Q_OBJECT;

    private:
        friend class UBRecordingControlsTest;
        UBPodcastController(QObject* pParent = 0);
        virtual ~UBPodcastController();

    public:
        static UBPodcastController* instance();

        virtual bool eventFilter(QObject *obj, QEvent *event);

        virtual QStringList audioRecordingDevices();
        QStringList audioOutputDevices() const;
        QStringList cameraDevices() const;
        QString selectedAudioInputDevice() const;
        QString selectedAudioOutputDevice() const;
        QString configuredAudioInputDevice() const;
        QString configuredAudioOutputDevice() const;
        enum AudioSourceMode { MicrophoneOnly = 0, SystemOnly, MicrophoneAndSystem, NoAudio };
        AudioSourceMode audioSourceMode() const;
        void selectAudioSourceMode(AudioSourceMode mode);
        QString selectedCameraDevice() const;
        void selectAudioInputDevice(const QString &deviceName);
        void selectAudioOutputDevice(const QString &deviceName);
        void selectCameraDevice(const QString &deviceName);
        int cameraWidthPercent() const;
        void setCameraWidthPercent(int percent);

        QList<QAction*> audioRecordingDevicesActions();
        QList<QAction*> videoSizeActions();
        QList<QAction*> desktopCaptureModeActions();
        QAction *desktopPenPassthroughAction() const { return mDesktopPenPassthroughAction; }
        QAction *returnToBoardAction() const { return mReturnToBoardAction; }

        enum DesktopCaptureMode
        {
            FullScreenCapture = 0,
            AreaCapture,
            ApplicationWindowCapture
        };

        QString captureSourceLabel() const;
        void setDesktopCaptureMode(DesktopCaptureMode mode);
        bool prepareDesktopCapture();

        enum RecordingState
        {
            Stopped = 0, Recording, Paused, Stopping
        };
        RecordingState recordingState() const { return mRecordingState; }

    signals:

        void recordingStateChanged(UBPodcastController::RecordingState);

        void recordingProgressChanged(qint64 ms);

    public slots:

        void start();
        void stop();
        void restart();

        void pause();
        void unpause();

        void toggleRecordingPalette(bool visible);

        void recordToggled(bool record);
        void pauseToggled(bool pause);

    protected:

        virtual void setSourceWidget(QWidget* pWidget);

        virtual void timerEvent(QTimerEvent *event);

    private slots:

        void processScreenGrabingTimerEvent();

        void processScenePaintEvent();

        void sceneChanged(const QList<QRectF> & region);
        void sceneBackgroundChanged();

        void activeSceneChanged();

        void applicationMainModeChanged(UBApplicationController::MainMode pMode);

        void applicationDesktopMode(bool displayed);

        void webActiveWebPageChanged(WebView* pWebView);

        void encodingStatus(const QString& pStatus);

        void encodingFinished(bool ok);

        void encodingError(const QString& message);

        void applicationAboutToQuit();

        void groupActionTriggered(QAction*);

        void updateActionState();

        void desktopCaptureModeTriggered(QAction* action);

        void cameraToggled(bool enabled);

    private:
        void widgetSizeChanged(const QSizeF size);

        void setRecordingState(RecordingState pRecordingState);
        bool prepareCleanScreenRecording();
        void updateCleanScreenRecording();
        QList<QWidget *> cleanScreenControls() const;

        void positionRecordingPalette(bool desktopMode);
        void scheduleOverlayUpdate();
        bool needsRecordingControls() const;

        void positionCameraPreview();

        QRect cameraPreviewSourceRect() const;

        void compositeCameraPreview(QImage &frame);

        QRect currentDesktopCaptureRect() const;

        QPixmap grabDesktopCapture() const;

        void sendLatestPixmapToEncoder();
        void boardPainted(const QRectF& region);
        void queueBoardDamage(const QRectF& region);
        bool refreshBoardCapture();

        QString saveRecordingAs(const QString& temporaryFilePath);

        qint64 elapsedRecordingMs() const;

        void stopRecordingTimers();

        void reportRecordingFailure(const QString& message);

        void captureFrameUnavailable();
        void completeRecordingRestart(const QString &workingFilePath);
        void updateRecordingAreaIndicator();
        void setDesktopPenPassthrough(bool enabled);
        bool desktopPenPassthroughEnabled() const;

        static UBPodcastController* sInstance;

        QPointer<UBAbstractVideoEncoder> mVideoEncoder;

        QElapsedTimer mMonotonicTimer;
        UBRecordingClock mRecordingClock;
        QString mEncodingError;
        qint64 mCaptureFailureStartedAt = -1;

        QQueue<QRectF> mSceneRepaintRectQueue;

        bool mInitialized;
        bool mEmptyChapter;

        QImage mLatestCapture;

        int mVideoFramesPerSecondAtStart;
        QSize mVideoFrameSizeAtStart;
        long mVideoBitsPerSecondAtStart;

        static unsigned int sBackgroundColor;

        QWidget* mSourceWidget;
        bool mIsDesktopMode;

        std::shared_ptr<UBGraphicsScene> mSourceScene;

        QTransform mViewToVideoTransform;

        int mScreenGrabingTimerEventID;
        int mRecordingProgressTimerEventID;

        int mPartNumber;

        void startNextChapter();

        UBPodcastRecordingPalette *mRecordingPalette;
        UBCameraPreviewWindow *mCameraPreview;
        QWidget *mRecordingAreaIndicator;
        UBCleanScreenRecording *mCleanScreenRecording;

        RecordingState mRecordingState;

        bool mApplicationIsClosing;
        bool mStarting = false;
        bool mOverlayUpdatePending = false;
        QPoint mBoardPaletteOffset;
        bool mBoardPaletteMoved = false;
        bool mRestartRequested = false;
        bool mRestartConfirmationOpen = false;

        QAction *mDefaultAudioInputDeviceAction;
        QAction *mNoAudioInputDeviceAction;

        QList<QAction*> mAudioInputDevicesActions;
        QList<QAction*> mVideoSizesActions;
        QList<QAction*> mDesktopCaptureModeActions;

        QAction* mSmallVideoSizeAction;
        QAction* mMediumVideoSizeAction;
        QAction* mFullVideoSizeAction;

        QAction* mFullScreenCaptureAction;
        QAction* mAreaCaptureAction;
        QAction* mApplicationWindowCaptureAction;
        QAction *mDesktopPenPassthroughAction = nullptr;
        QAction *mReturnToBoardAction = nullptr;

        DesktopCaptureMode mDesktopCaptureMode;
        bool mDesktopCapturePrepared;
        QRect mDesktopCaptureRect;
        quintptr mDesktopCaptureWindowId;
        QString mDesktopCaptureWindowTitle;

        QString mPodcastRecordingPath;
        QString mSuggestedRecordingFilePath;

        // Geometry that the pixels in mLatestCapture actually represent.
        QTransform mCapturedViewportTransform;
        QSize mCapturedViewportSize;

};

#endif /* UBPODCASTCONTROLLER_H_ */
