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




#include "UBPodcastRecordingPalette.h"

#include "UBPodcastController.h"

#include "core/UBApplication.h"

#include "gui/UBResources.h"
#include "gui/UBUiTheme.h"

#include "core/UBSettings.h"

#include "gui/UBMainWindow.h"

#include "core/memcheck.h"

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace
{
    enum class RecordingDeviceIcon
    {
        Microphone,
        Speaker,
        Camera
    };

    QIcon recordingDeviceIcon(RecordingDeviceIcon type)
    {
        if (type == RecordingDeviceIcon::Microphone)
            return UBUiTheme::icon(QStringLiteral("mic"));
        if (type == RecordingDeviceIcon::Speaker)
            return UBUiTheme::icon(QStringLiteral("volume"));
        return UBUiTheme::icon(QStringLiteral("camera"));
    }
}

UBPodcastRecordingPalette::UBPodcastRecordingPalette(QWidget *parent)
     : UBActionPalette(Qt::Horizontal, parent)
     , mTimerLabel(nullptr)
     , mSourceLabel(nullptr)
     , mLevelMeter(nullptr)
     , mCameraAction(nullptr)
     , mRestartAction(nullptr)
     , mCameraEnabledAction(nullptr)
     , mAudioSourceMenu(nullptr)
     , mMicrophoneMenu(nullptr)
     , mSpeakerMenu(nullptr)
     , mCameraMenu(nullptr)
{
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setAttribute(Qt::WA_NoMousePropagation, true);
    setWindowFlag(Qt::WindowStaysOnTopHint, true);
    setWindowTitle(QStringLiteral("录制控制"));
    setGrip(false);
    setWindowOpacity(0.98);

    QLayout *paletteLayout = layout();
    paletteLayout->setContentsMargins(12, 9, 12, 9);
    paletteLayout->setSpacing(6);

    QAction *recordAction = UBApplication::mainWindow->actionPodcastRecord;
    QAction *pauseAction = UBApplication::mainWindow->actionPodcastPause;
    QAction *configAction = UBApplication::mainWindow->actionPodcastConfig;

    recordAction->setIcon(UBUiTheme::icon(QStringLiteral("record")));
    recordAction->setText(QStringLiteral("录制"));
    recordAction->setToolTip(QStringLiteral("录制"));
    pauseAction->setIcon(UBUiTheme::icon(QStringLiteral("pause")));
    pauseAction->setText(QStringLiteral("暂停"));
    pauseAction->setToolTip(QStringLiteral("暂停"));
    configAction->setIcon(UBUiTheme::icon(QStringLiteral("settings")));
    configAction->setToolTip(QStringLiteral("录制设置"));

    addAction(recordAction);
    addAction(pauseAction);

    mRestartAction = new QAction(UBUiTheme::icon(QStringLiteral("rotate")),
            QStringLiteral("重录"), this);
    mRestartAction->setObjectName(QStringLiteral("actionPodcastRestart"));
    mRestartAction->setToolTip(QStringLiteral("重新录制（确认后丢弃本次未保存的视频）"));
    mRestartAction->setEnabled(false);
    connect(mRestartAction, &QAction::triggered, this, &UBPodcastRecordingPalette::restartRequested);
    addAction(mRestartAction);

    auto *status = new QWidget(this);
    status->setFixedSize(126, 40);
    auto *statusLayout = new QVBoxLayout(status);
    statusLayout->setContentsMargins(0, 0, 0, 0);
    statusLayout->setSpacing(0);
    mTimerLabel = new QLabel(status);
    mTimerLabel->setObjectName(QStringLiteral("recordingElapsed"));
    mTimerLabel->setAlignment(Qt::AlignCenter);
    mTimerLabel->setMinimumWidth(56);
    mTimerLabel->setStyleSheet(QStringLiteral(
        "QLabel { color: #202936; font-size: 13px; font-weight: 600; "
        "font-family: 'Segoe UI'; background: transparent; border: none; "
        "padding: 0 4px; }"));
    recordingProgressChanged(0);

    statusLayout->addWidget(mTimerLabel);
    mSourceLabel = new QLabel(status);
    mSourceLabel->setObjectName(QStringLiteral("recordingSource"));
    mSourceLabel->setAlignment(Qt::AlignCenter);
    mSourceLabel->setStyleSheet(QStringLiteral(
        "QLabel { color: #475b73; font-size: 12px; background: transparent; border: none; padding: 0; }"
        "QLabel[paused=true] { color: #9a510a; font-weight: 600; }"));
    statusLayout->addWidget(mSourceLabel);
    layout()->addWidget(status);
    refreshSource();

    mLevelMeter = new UBVuMeter(this);
    mLevelMeter->setFixedSize(5, 26);

    layout()->addWidget(mLevelMeter);

    mCameraAction = new QAction(recordingDeviceIcon(RecordingDeviceIcon::Camera),
            QStringLiteral("摄像头"), this);
    mCameraAction->setObjectName(QStringLiteral("recordingCameraToggle"));
    mCameraAction->setCheckable(true);
    mCameraAction->setToolTip(QStringLiteral("开启摄像头"));
    connect(mCameraAction, &QAction::toggled,
            this, &UBPodcastRecordingPalette::cameraToggled);
    addAction(mCameraAction);

    addAction(configAction);

    auto *controller = UBPodcastController::instance();
    const QList<QAction *> desktopActions {controller->desktopPenPassthroughAction(),
                                           controller->returnToBoardAction()};
    for (QAction *action : desktopActions)
        if (action)
            addAction(action);

    const QString buttonStyle = QStringLiteral(
        "QToolButton { background: transparent; border: 1px solid transparent; "
        "border-radius: 10px; padding: 6px; }"
        "QToolButton:hover { background: #f5f7fa; "
        "border-color: #dbe2eb; }"
        "QToolButton:pressed, QToolButton:checked { background: #eaf1ff; "
        "border-color: #9cbbfb; }"
        "QToolButton:disabled { background: transparent; border-color: transparent; }"
        "QToolButton::menu-indicator { image: none; }"
    );

    for (QAction *action : {recordAction, pauseAction, mRestartAction,
                            mCameraAction, configAction})
    {
        if (QToolButton *button = getButtonFromAction(action))
        {
            button->setFixedSize(40, 40);
            button->setIconSize(QSize(24, 24));
            button->setStyleSheet(buttonStyle);
            button->setCursor(Qt::ArrowCursor);
            button->setAccessibleName(action->text());
        }
    }
    for (QAction *action : desktopActions)
    {
        if (!action)
            continue;
        auto *button = getButtonFromAction(action);
        button->setObjectName(action->objectName() + QStringLiteral("Button"));
        button->setToolButtonStyle(Qt::ToolButtonTextOnly);
        button->setMinimumSize(72, 40);
        button->setStyleSheet(buttonStyle + QStringLiteral(
            "QToolButton { border-color: #d7e0ef; color: #202936; padding: 6px 10px; }"
            "QToolButton:checked { color: #1d4ed8; }"
            "QToolButton:focus { border-color: #2563eb; }"
            "QToolButton:disabled { color: #718096; }"));
        button->setFocusPolicy(Qt::StrongFocus);
        button->setAccessibleName(action == controller->desktopPenPassthroughAction()
                ? QStringLiteral("仅录制（手写板直通）") : action->text());
        button->setVisible(action->isVisible());
    }

    mAudioSourceMenu = new QMenu(QStringLiteral("声音来源"), this);
    mAudioSourceMenu->setObjectName(QStringLiteral("recordingAudioSourceMenu"));
    mAudioSourceMenu->setIcon(recordingDeviceIcon(RecordingDeviceIcon::Microphone));
    mAudioSourceMenu->setToolTipsVisible(true);
    auto *sourceGroup = new QActionGroup(mAudioSourceMenu);
    sourceGroup->setExclusive(true);
    const QList<QPair<QString, UBPodcastController::AudioSourceMode>> sources {
        {QStringLiteral("仅录制麦克风"), UBPodcastController::MicrophoneOnly},
        {QStringLiteral("仅录制电脑声音"), UBPodcastController::SystemOnly},
        {QStringLiteral("同时录制麦克风和电脑声音"), UBPodcastController::MicrophoneAndSystem}
    };
    for (const auto &source : sources)
    {
        QAction *action = mAudioSourceMenu->addAction(source.first);
        action->setCheckable(true);
        action->setData(static_cast<int>(source.second));
        sourceGroup->addAction(action);
        if (source.second == UBPodcastController::MicrophoneAndSystem)
            action->setToolTip(QStringLiteral("同时录制两种声音时，建议使用耳机以避免回声"));
#ifndef Q_OS_WIN
        if (source.second != UBPodcastController::MicrophoneOnly) action->setEnabled(false);
#endif
    }
    // Keep the existing silent-video option separate from the three sources.
    mAudioSourceMenu->addSeparator();
    QAction *silent = mAudioSourceMenu->addAction(QStringLiteral("不录制声音"));
    silent->setCheckable(true);
    silent->setData(static_cast<int>(UBPodcastController::NoAudio));
    sourceGroup->addAction(silent);
    connect(sourceGroup, &QActionGroup::triggered, this, [](QAction *action) {
        UBPodcastController::instance()->selectAudioSourceMode(
                static_cast<UBPodcastController::AudioSourceMode>(action->data().toInt()));
    });
    connect(mAudioSourceMenu, &QMenu::aboutToShow, this, [sourceGroup] {
        const auto mode = UBPodcastController::instance()->audioSourceMode();
        for (QAction *action : sourceGroup->actions())
            action->setChecked(action->data().toInt() == static_cast<int>(mode));
    });

    mMicrophoneMenu = new QMenu(QStringLiteral("麦克风设备"), this);
    mMicrophoneMenu->setObjectName(QStringLiteral("recordingMicrophoneMenu"));
    mMicrophoneMenu->setIcon(recordingDeviceIcon(RecordingDeviceIcon::Microphone));
    connect(mMicrophoneMenu, &QMenu::aboutToShow,
            this, &UBPodcastRecordingPalette::populateMicrophoneMenu);

    mSpeakerMenu = new QMenu(QStringLiteral("电脑声音设备（扬声器 / 耳机）"), this);
    mSpeakerMenu->setObjectName(QStringLiteral("recordingSpeakerMenu"));
#ifndef Q_OS_WIN
    mSpeakerMenu->setEnabled(false);
#endif
    mSpeakerMenu->setIcon(recordingDeviceIcon(RecordingDeviceIcon::Speaker));
    connect(mSpeakerMenu, &QMenu::aboutToShow,
            this, &UBPodcastRecordingPalette::populateSpeakerMenu);

    mCameraMenu = new QMenu(QStringLiteral("摄像头"), this);
    mCameraMenu->setObjectName(QStringLiteral("recordingCameraMenu"));
    mCameraMenu->setIcon(recordingDeviceIcon(RecordingDeviceIcon::Camera));
    connect(mCameraMenu, &QMenu::aboutToShow,
            this, &UBPodcastRecordingPalette::populateCameraMenu);

#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
    foreach(QObject* menuWidget, configAction->associatedObjects())
#else
    foreach(QWidget* menuWidget, configAction->associatedWidgets())
#endif
    {
        QToolButton *tb = qobject_cast<QToolButton*>(menuWidget);

        if (tb && !tb->menu())
        {
            tb->setIconSize(QSize(24, 24));
            tb->setObjectName("ubButtonMenu");
            tb->setPopupMode(QToolButton::InstantPopup);
            QMenu* menu = new QMenu(this);
            menu->setObjectName(QStringLiteral("recordingSettingsMenu"));
            QMenu *qualityMenu = menu->addMenu(UBUiTheme::icon(QStringLiteral("monitor")),
                    QStringLiteral("画质"));
            qualityMenu->setObjectName(QStringLiteral("recordingQualityMenu"));

            foreach(QAction* videoSizeAction, UBPodcastController::instance()->videoSizeActions())
            {
                qualityMenu->addAction(videoSizeAction);
            }

            // Keep every choice within two menu levels: devices are siblings
            // of the sound-source selector, never nested underneath it.
            menu->addSeparator();
            menu->addMenu(mAudioSourceMenu);
            menu->addMenu(mMicrophoneMenu);
            menu->addMenu(mSpeakerMenu);
            menu->addSeparator();
            menu->addMenu(mCameraMenu);
            connect(menu, &QMenu::aboutToShow, this, [this, qualityMenu, controller] {
                const bool idle = controller->recordingState() == UBPodcastController::Stopped;
                // Camera framing can be changed live. Keep encoder and sound
                // settings immutable until the current file is finished.
                qualityMenu->setEnabled(idle);
                mAudioSourceMenu->setEnabled(idle);
                mMicrophoneMenu->setEnabled(idle);
#ifdef Q_OS_WIN
                mSpeakerMenu->setEnabled(idle);
#endif
            });
            tb->setMenu(menu);
        }
    }

    adjustSize();
    ensureSystemTopMost();
}


UBPodcastRecordingPalette::~UBPodcastRecordingPalette()
{
    // NOOP
}


void UBPodcastRecordingPalette::refreshSource()
{
    const auto *controller = UBPodcastController::instance();
    const auto state = controller->recordingState();
    const QString microphone = controller->selectedAudioInputDevice();
    const QString speaker = controller->selectedAudioOutputDevice();
    QStringList sources, details;
    if (microphone != QStringLiteral("None")) {
        sources << QStringLiteral("麦克风");
        details << QStringLiteral("麦克风：%1").arg(microphone == QStringLiteral("Default")
                ? QStringLiteral("系统默认") : microphone);
    }
    if (speaker != QStringLiteral("None")) {
        sources << QStringLiteral("电脑");
        details << QStringLiteral("电脑声音：%1").arg(speaker == QStringLiteral("Default")
                ? QStringLiteral("系统默认") : speaker);
    }
    if (sources.isEmpty())
        sources << QStringLiteral("无声");
    const QString source = controller->captureSourceLabel() + QStringLiteral(" · ")
            + sources.join(QStringLiteral("＋"));
    details.prepend(source);
    if (mCameraAction)
        setCameraChecked(mCameraAction->isChecked());
    mTimerLabel->parentWidget()->setToolTip(details.join(QLatin1Char('\n')).toHtmlEscaped());
    mSourceLabel->setVisible(state != UBPodcastController::Recording);
    mSourceLabel->setProperty("paused", state == UBPodcastController::Paused);
    mSourceLabel->style()->unpolish(mSourceLabel);
    mSourceLabel->style()->polish(mSourceLabel);
    mSourceLabel->setText(state == UBPodcastController::Paused ? QStringLiteral("已暂停")
            : state == UBPodcastController::Stopping ? QStringLiteral("正在保存") : source);
}

void UBPodcastRecordingPalette::recordingStateChanged(UBPodcastController::RecordingState state)
{
    refreshSource();
    QAction *recordAction = UBApplication::mainWindow->actionPodcastRecord;
    QAction *pauseAction = UBApplication::mainWindow->actionPodcastPause;
    // Playback actions listen to triggered(), not toggled(): let Qt propagate
    // programmatic state changes to every associated button.
    mRestartAction->setEnabled(state == UBPodcastController::Recording
            || state == UBPodcastController::Paused);
    const bool idle = state == UBPodcastController::Stopped;
    if (idle) {
        recordingProgressChanged(0);
        audioLevelChanged(0);
    }
    mCameraAction->setEnabled(state != UBPodcastController::Stopping);
    UBApplication::mainWindow->actionPodcastConfig->setEnabled(state != UBPodcastController::Stopping);
    const QString unavailableHint = state == UBPodcastController::Stopping
            ? QStringLiteral("请等待视频处理和保存结束")
            : QStringLiteral("请先结束录制");
    auto *controller = UBPodcastController::instance();
    if (auto *action = controller->desktopPenPassthroughAction())
    {
        action->setEnabled(idle);
        action->setToolTip(idle
                ? QStringLiteral("仅录制（手写板直通）：在目标应用里书写。再次点击恢复 OpenBoard 批注。")
                : unavailableHint);
    }
    controller->returnToBoardAction()->setEnabled(idle);
    controller->returnToBoardAction()->setToolTip(idle
            ? QStringLiteral("返回当前白板页面") : unavailableHint);

    if (state == UBPodcastController::Recording)
    {
        recordAction->setChecked(true);
        recordAction->setEnabled(true);
        recordAction->setIcon(UBUiTheme::icon(QStringLiteral("stop")));
        recordAction->setText(QStringLiteral("停止"));
        recordAction->setToolTip(QStringLiteral("停止"));

        pauseAction->setChecked(false);
        pauseAction->setEnabled(true);
        pauseAction->setIcon(UBUiTheme::icon(QStringLiteral("pause")));
        pauseAction->setText(QStringLiteral("暂停"));
        pauseAction->setToolTip(QStringLiteral("暂停"));

    }
    else if (state == UBPodcastController::Stopped)
    {
        recordAction->setChecked(false);
        recordAction->setEnabled(true);
        recordAction->setIcon(UBUiTheme::icon(QStringLiteral("record")));
        recordAction->setText(QStringLiteral("录制"));
        recordAction->setToolTip(QStringLiteral("录制"));

        pauseAction->setChecked(false);
        pauseAction->setEnabled(false);
        pauseAction->setIcon(UBUiTheme::icon(QStringLiteral("pause")));
        pauseAction->setText(QStringLiteral("暂停"));
        pauseAction->setToolTip(QStringLiteral("暂停"));

    }
    else if (state == UBPodcastController::Paused)
    {
        recordAction->setChecked(true);
        recordAction->setEnabled(true);
        recordAction->setIcon(UBUiTheme::icon(QStringLiteral("stop")));
        recordAction->setText(QStringLiteral("停止"));
        recordAction->setToolTip(QStringLiteral("停止"));

        pauseAction->setChecked(true);
        pauseAction->setEnabled(true);
        pauseAction->setIcon(UBUiTheme::icon(QStringLiteral("play")));
        pauseAction->setText(QStringLiteral("继续"));
        pauseAction->setToolTip(QStringLiteral("继续录制"));

    }
    else
    {
        recordAction->setIcon(UBUiTheme::icon(QStringLiteral("stop")));
        recordAction->setText(QStringLiteral("正在保存"));
        recordAction->setToolTip(unavailableHint);
        recordAction->setEnabled(false);
        pauseAction->setEnabled(false);
    }

    getButtonFromAction(recordAction)->setAccessibleName(recordAction->text());
    getButtonFromAction(pauseAction)->setAccessibleName(pauseAction->text());
    // Native Save As can suspend Qt paint delivery during its modal loop.
    if (state == UBPodcastController::Stopping && isVisible())
        repaint();
}

void UBPodcastRecordingPalette::recordingProgressChanged(qint64 ms)
{
    const qint64 min = qMax<qint64>(0, ms) / 60000;
    const qint64 seconds = (qMax<qint64>(0, ms) / 1000) % 60;

    mTimerLabel->setText(QString("%1:%2").arg(min, 2, 10, QChar('0')).arg(seconds, 2, 10, QChar('0')));
}


void UBPodcastRecordingPalette::audioLevelChanged(quint8 level)
{
    mLevelMeter->setVolume(level);
}


UBVuMeter::UBVuMeter(QWidget* pParent)
    : QWidget(pParent)
    , mVolume(0)
{
    // NOOP
}


UBVuMeter::~UBVuMeter()
{
    // NOOP
}

void UBVuMeter::setVolume(quint8 pVolume)
{
    if (mVolume != pVolume)
    {
        mVolume = pVolume;
        update();
    }
}


void UBVuMeter::paintEvent(QPaintEvent* e)
{
    Q_UNUSED(e);

    QPainter painter(this);

    painter.setRenderHint(QPainter::Antialiasing);
    const QRectF track(0, 0, width(), height());
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor("#e2e7ee"));
    painter.drawRoundedRect(track, width() / 2.0, width() / 2.0);

    const qreal levelHeight = track.height() * mVolume / 255.0;
    if (levelHeight > 0.5)
    {
        QRectF levelRect(0, track.bottom() - levelHeight + 1, width(), levelHeight);
        QColor levelColor = mVolume > 220 ? QColor("#dc3545") : QColor("#258560");
        painter.setBrush(levelColor);
        painter.drawRoundedRect(levelRect, width() / 2.0, width() / 2.0);
    }
}

void UBPodcastRecordingPalette::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event);

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);

    const QRectF panel = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    QLinearGradient background(panel.topLeft(), panel.bottomLeft());
    background.setColorAt(0.0, QColor(255, 255, 255, 248));
    background.setColorAt(1.0, QColor(251, 252, 254, 248));
    painter.setBrush(background);
    painter.setPen(QPen(QColor("#cbd6e5"), 1.0));
    painter.drawRoundedRect(panel, radius(), radius());
}

int UBPodcastRecordingPalette::radius()
{
    return 15;
}

void UBPodcastRecordingPalette::setCameraChecked(bool checked)
{
    if (mCameraAction && mCameraAction->isChecked() != checked)
    {
        QSignalBlocker blocker(mCameraAction);
        mCameraAction->setChecked(checked);
    }
    if (mCameraEnabledAction && mCameraEnabledAction->isChecked() != checked)
    {
        QSignalBlocker blocker(mCameraEnabledAction);
        mCameraEnabledAction->setChecked(checked);
    }
    const QString label = checked ? QStringLiteral("关闭摄像头") : QStringLiteral("开启摄像头");
    const QString hint = checked ? QStringLiteral("摄像头画面会录入视频。拖动边角可调整大小。")
                                 : QStringLiteral("开启后，摄像头画面会录入视频。");
    mCameraAction->setToolTip(label + QLatin1Char('\n') + hint);
    if (auto *button = getButtonFromAction(mCameraAction)) {
        button->setAccessibleName(label);
        button->setAccessibleDescription(hint);
    }
}

void UBPodcastRecordingPalette::populateMicrophoneMenu()
{
    mMicrophoneMenu->clear();
    UBPodcastController *controller = UBPodcastController::instance();
    const QString selected = controller->configuredAudioInputDevice();

    auto addChoice = [this, controller, &selected](const QString &label,
            const QString &value) {
        QAction *action = mMicrophoneMenu->addAction(label);
        action->setCheckable(true);
        action->setChecked(selected == value);
        connect(action, &QAction::triggered, this,
                [controller, value]() { controller->selectAudioInputDevice(value); });
    };

    addChoice(QStringLiteral("默认麦克风"), QStringLiteral("Default"));
    mMicrophoneMenu->addSeparator();
    const QStringList devices = controller->audioRecordingDevices();
    for (const QString &device : devices)
        addChoice(device, device);
    if (devices.isEmpty())
    {
        QAction *empty = mMicrophoneMenu->addAction(QStringLiteral("未检测到麦克风"));
        empty->setEnabled(false);
    }
}

void UBPodcastRecordingPalette::populateSpeakerMenu()
{
    mSpeakerMenu->clear();
    UBPodcastController *controller = UBPodcastController::instance();
    const QString selected = controller->configuredAudioOutputDevice();

    auto addChoice = [this, controller, &selected](const QString &label,
            const QString &value) {
        QAction *action = mSpeakerMenu->addAction(label);
        action->setCheckable(true);
        action->setChecked(selected == value);
        connect(action, &QAction::triggered, this,
                [controller, value]() { controller->selectAudioOutputDevice(value); });
    };

    addChoice(QStringLiteral("默认播放设备（扬声器 / 耳机）"), QStringLiteral("Default"));
    mSpeakerMenu->addSeparator();
    const QStringList devices = controller->audioOutputDevices();
    for (const QString &device : devices)
        addChoice(device, device);
    if (devices.isEmpty())
    {
        QAction *empty = mSpeakerMenu->addAction(QStringLiteral("未检测到扬声器"));
        empty->setEnabled(false);
    }
}

void UBPodcastRecordingPalette::populateCameraMenu()
{
    mCameraEnabledAction = nullptr;
    mCameraMenu->clear();
    UBPodcastController *controller = UBPodcastController::instance();

    mCameraEnabledAction = mCameraMenu->addAction(QStringLiteral("录入摄像头画面"));
    mCameraEnabledAction->setCheckable(true);
    mCameraEnabledAction->setChecked(mCameraAction->isChecked());
    connect(mCameraEnabledAction, &QAction::triggered, mCameraAction, &QAction::setChecked);

    const int current = controller->cameraWidthPercent();
    mCameraMenu->addSeparator();
    const auto addSize = [this, controller, current](const QString &name, int percent) {
        auto *action = mCameraMenu->addAction(QStringLiteral("%1（%2%）").arg(name).arg(percent));
        action->setObjectName(QStringLiteral("cameraWidth%1").arg(percent));
        action->setCheckable(true);
        action->setChecked(percent == current);
        action->setToolTip(QStringLiteral("按录制区域宽度等比缩放，也可拖动预览边角微调"));
        connect(action, &QAction::triggered, controller, [controller, percent] {
            controller->setCameraWidthPercent(percent);
        });
    };
    addSize(QStringLiteral("小窗"), 16);
    addSize(QStringLiteral("适中"), 24);
    addSize(QStringLiteral("大窗"), 36);
    if (current != 16 && current != 24 && current != 36)
        addSize(QStringLiteral("自定义"), current);
    if (controller->recordingState() != UBPodcastController::Stopped)
        return;

    mCameraMenu->addSeparator();
    const QString selected = controller->selectedCameraDevice();
    auto addChoice = [this, controller, &selected](const QString &label,
            const QString &value) {
        QAction *action = mCameraMenu->addAction(label);
        action->setCheckable(true);
        action->setChecked(selected == value);
        connect(action, &QAction::triggered, this,
                [controller, value]() { controller->selectCameraDevice(value); });
    };

    addChoice(QStringLiteral("默认摄像头"), QStringLiteral("Default"));
    mCameraMenu->addSeparator();
    const QStringList devices = controller->cameraDevices();
    for (const QString &device : devices)
        addChoice(device, device);
    if (devices.isEmpty())
    {
        QAction *empty = mCameraMenu->addAction(QStringLiteral("未检测到摄像头"));
        empty->setEnabled(false);
    }
}

void UBPodcastRecordingPalette::moveEvent(QMoveEvent *event)
{
    UBActionPalette::moveEvent(event);
    ensureSystemTopMost();
}

void UBPodcastRecordingPalette::showEvent(QShowEvent *event)
{
    refreshSource();
    UBActionPalette::showEvent(event);
    ensureSystemTopMost();
    emit visibilityChanged(true);
}

void UBPodcastRecordingPalette::hideEvent(QHideEvent *event)
{
    UBActionPalette::hideEvent(event);
    emit visibilityChanged(false);
}

void UBPodcastRecordingPalette::setNativeOwner(QWidget *owner)
{
#ifdef Q_OS_WIN
    if (!winId())
        return;

    const HWND ownerWindow = owner
            ? reinterpret_cast<HWND>(owner->winId()) : nullptr;
    SetWindowLongPtr(reinterpret_cast<HWND>(winId()), GWLP_HWNDPARENT,
            reinterpret_cast<LONG_PTR>(ownerWindow));
    ensureSystemTopMost();
#else
    Q_UNUSED(owner);
#endif
}

void UBPodcastRecordingPalette::reveal()
{
    if (isMinimized())
        showNormal();
    else if (!isVisible())
        show();
    ensureSystemTopMost();
}

void UBPodcastRecordingPalette::ensureSystemTopMost()
{
    if (!isWindow())
        return;

    if (isVisible())
        raise();

#ifdef Q_OS_WIN
    if (winId())
    {
        SetWindowPos(reinterpret_cast<HWND>(winId()), HWND_TOPMOST,
                0, 0, 0, 0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | (isVisible() ? SWP_SHOWWINDOW : 0));
    }
#endif
}
