// Production recorder, Qt save dialog and generated test chart. Never capture
// the desktop or activate a physical microphone/camera during this fixture.
#define main oldPasteMain
#define runTests oldPasteTests
#define runWhenReady oldPasteReady
#include "paste_position_native.cpp"
#undef main
#undef runTests
#undef runWhenReady
#include <QVideoFrame>
#include <QVideoSink>
#include "podcast/UBAbstractVideoEncoder.h"
#include "podcast/ffmpeg/UBFFmpegVideoEncoder.h"
#include "podcast/UBPodcastController.h"
#include "podcast/UBCameraPreviewWindow.h"
#include "podcast/UBPodcastRecordingPalette.h"
#include "board/UBBoardOverview.h"

static QString output;
using Recorder = UBPodcastController;

static void waitUi(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

static QRect globalRect(QWidget *w)
{
    return QRect(w->mapToGlobal(QPoint()), w->size());
}

static void finishVideo(UBPodcastRecordingPalette *strip, const QString &name, bool cancelOnce = false)
{
    auto *rec = Recorder::instance();
    auto *main = UBApplication::mainWindow;
    auto *record = strip->getButtonFromAction(main->actionPodcastRecord);
    auto *status = strip->findChild<QLabel*>("recordingSource");
    const QString path = QDir(output).filePath(name + ".mp4");
    QEventLoop loop;
    bool protectedSave = false;
    int shown = 0;
    QObject::connect(rec, &Recorder::recordingStateChanged, &loop, [&](auto state) {
        if (state == Recorder::Stopped) loop.quit();
    });
    QTimer driver;
    QObject::connect(&driver, &QTimer::timeout, &loop, [&] {
        auto *modal = QApplication::activeModalWidget();
        if (auto *box = qobject_cast<QMessageBox*>(modal)) {
            if (box->windowTitle() == "放弃录制")
                box->button(QMessageBox::No)->click();
            return;
        }
        auto *save = qobject_cast<QFileDialog*>(modal);
        if (!save || save->objectName() != "recordingSaveDialog") return;
        ++shown;
        protectedSave = rec->recordingState() == Recorder::Stopping
                && !record->isEnabled() && status->text() == "正在保存";
        strip->grab().save(output + "/saving.png");
        if (cancelOnce && shown == 1) {
            save->reject();
            return;
        }
        driver.stop();
        save->setDirectory(output);
        auto *fileName = save->findChild<QLineEdit*>("fileNameEdit");
        if (fileName) fileName->setText(QFileInfo(path).fileName());
        static_cast<QDialog*>(save)->accept();
    });
    driver.start(40);
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    record->click();
    if (rec->recordingState() != Recorder::Stopped) loop.exec();
    check(protectedSave && shown == (cancelOnce ? 2 : 1), "saving cannot start another session");
    check(rec->recordingState() == Recorder::Stopped && QFileInfo(path).size() > 0, "saved complete MP4 via Save As");
}

static void mouseDrag(QWidget* widget, const QPoint& start, const QPoint& delta)
{
    const auto from = widget->mapToGlobal(start);
    // Let Qt do hit testing and pointer capture, including over a live pen tool.
    auto *window = widget->window()->windowHandle();
    auto send = [window](QEvent::Type type, QPoint global) {
        QMouseEvent event(type, window->mapFromGlobal(global), global,
                          type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                          type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(window, &event);
    };
    send(QEvent::MouseButtonPress, from);
    send(QEvent::MouseMove, from + delta / 2);
    send(QEvent::MouseMove, from + delta);
    send(QEvent::MouseButtonRelease, from + delta);
    settle();
}

static void verifyCameraVideo()
{
    QProcess decoder;
    decoder.start("ffmpeg", {"-v","error","-xerror","-i",output+"/camera.mp4",
                            "-vf","fps=10,scale=1100:540","-pix_fmt","rgb24","-f","rawvideo","-"});
    check(decoder.waitForFinished(30000) && decoder.exitCode()==0, "decoded full H.264 camera file");
    const QByteArray data = decoder.readAllStandardOutput();
    constexpr int w=1100,h=540,step=w*h*3;
    const int frames = data.size()/step;
    check(frames > 8 && data.size()%step==0, "enough complete frames");
    int minWidth=w, maxWidth=0, lastEdges=0, lastX=0;
    for (int n=0; n<frames; ++n) {
        QImage image(reinterpret_cast<const uchar*>(data.constData()+n*step),w,h,w*3,QImage::Format_RGB888);
        QRect red, green;
        for (int y=0; y<h; y+=2)
            for (int x=0; x<w; x+=2) {
                auto c = image.pixelColor(x,y);
                if (c.red()>170 && c.green()<90 && c.blue()<150)
                    red |= QRect(x,y,1,1);
                if (c.green()>125 && c.red()<65 && c.blue()<138)
                    green |= QRect(x,y,1,1);
            }
        check(red.isValid() && green.isValid() && red.right()<green.left(), "live mirrored chart present");
        const auto frame = red.united(green);
        minWidth=qMin(minWidth,frame.width());
        maxWidth=qMax(maxWidth,frame.width());
        if (n==frames-1) {
            lastX=frame.x();
            bool white=false;
            for (int x=red.right()+3; x<green.left()-2; x++) {
                const int y = image.pixelColor(x,frame.center().y()).red();
                if ((!white && y>205) || (white && y<45)) {white=!white;++lastEdges;}
            }
            image.save(output+"/camera-decoded.png");
        }
    }
    qInfo()<<"MP4 width min/max, final x and chart transitions"<<minWidth<<maxWidth<<lastX<<lastEdges;
    check(minWidth<300 && maxWidth>450 && lastX<450, "camera presets, corner resize and move visible in MP4");
    check(lastEdges>=46, "MP4 retains contrast on all 24 black/white chart pairs");
}

class SyntheticDesktopEncoder final : public UBFFmpegVideoEncoder {
public:
    // Only the wall clock is synthetic. Use the normal sender and MP4 writer.
    void newPixmap(const QImage &frame, qint64) override
    {
        UBFFmpegVideoEncoder::newPixmap(frame,qRound(number++*1000./15));
    }
private:
    int number = 0;
};

static void verifyDesktopVideo(const QList<QRect> &targets)
{
    QProcess decoder;
    decoder.start("ffmpeg", {"-v","error","-xerror","-i",output+"/desktop.mp4",
                            "-fps_mode","passthrough","-pix_fmt","rgb24","-f","rawvideo","-"});
    check(decoder.waitForFinished(30000) && decoder.exitCode()==0,"decoded desktop camera file");
    const auto bytes = decoder.readAllStandardOutput();
    constexpr int w=1280,h=720,step=w*h*3;
    check(bytes.size()==targets.size()*step, "complete desktop MP4 frame count");
    check(targets[0].isValid() && targets[0].width()<targets[4].width()
          && !targets[0].intersects(targets[4]) && !targets[8].isValid() && targets[12].isValid(),
          "desktop exercise changes size, moves, hides and reopens the camera");
    for (int n=0; n<targets.size(); ++n) {
        QImage frame(reinterpret_cast<const uchar*>(bytes.constData()+step*n),w,h,w*3,QImage::Format_RGB888);
        QRect red, green;
        for (int y=0; y<h; y+=2) {
            for (int x=0; x<w; x+=2) {
                const auto c = frame.pixelColor(x,y);
                if (c.red()>170 && c.green()<85 && c.blue()<140)
                    red |= QRect(x,y,1,1);
                if (c.green()>125 && c.red()<65 && c.blue()<138)
                    green |= QRect(x,y,1,1);
            }
        }
        const QRect encoded = red.united(green);
        const auto &target = targets[n];
        if (n%4==0) {
            qInfo()<<"DESKTOP MP4 frame"<<n<<"expected"<<target<<"encoded"<<encoded;
            frame.save(output+QString("/desktop-%1.png").arg(n));
        }
        if (target.isEmpty())
            check(encoded.isEmpty(),"camera off leaves no avatar");
        else
            check(red.isValid() && green.isValid() && red.right()<green.left()
                  && target.adjusted(-4,-4,4,4).contains(encoded)
                  && encoded.contains(target.adjusted(6,6,-6,-6)),
                  "exactly one mirrored avatar in the expected padded desktop position");
    }
}

class UBRecordingControlsTest {
public:
    static void checkCamera(UBPodcastRecordingPalette *strip);
};

void UBRecordingControlsTest::checkCamera(UBPodcastRecordingPalette *strip)
{
    auto *rec = Recorder::instance();
    auto *main = UBApplication::mainWindow;
    auto *view = UBApplication::boardController->controlView();
    auto *menu = strip->findChild<QMenu*>("recordingCameraMenu");
    auto *settings = strip->findChild<QMenu*>("recordingSettingsMenu");
    auto *quality = strip->findChild<QMenu*>("recordingQualityMenu");
    check(menu && settings && quality, "camera settings in second menu level");
    menu->popup({60, 70});
    settle();
    auto *medium = menu->findChild<QAction*>("cameraWidth24");
    check(medium && medium->isEnabled(), "camera size preset available before starting");
    medium->trigger();
    menu->hide();
    check(!rec->mCameraPreview && rec->cameraWidthPercent() == 24, "size preference never opens hardware");
    strip->cameraToggled(false); // create the production preview, but not a camera
    auto *cam = rec->mCameraPreview;
    auto *sink = new QVideoSink(cam);
    cam->mVideoSink = sink;
    QObject::connect(sink, &QVideoSink::videoFrameChanged, cam, &UBCameraPreviewWindow::videoFrameChanged);
    QImage source(1920, 1080, QImage::Format_RGB32);
    source.fill(QColor("#183658"));
    {
        QPainter p(&source);
        p.fillRect(0, 0, 480, 1080, QColor("#0dac64"));
        p.fillRect(1440, 0, 480, 1080, QColor("#de3052"));
        for (int i=0; i<48; ++i)
            p.fillRect(480+i*20, 275, 20, 530, i%2 ? Qt::white : Qt::black);
    }
    cam->show();
    rec->positionCameraPreview();
    sink->videoFrameChanged(QVideoFrame(source));
    strip->setCameraChecked(true);
    settle();
    check(cam->hasFrame() && !cam->isCameraActive() && !cam->mCamera, "full HD synthetic camera frame accepted");
    auto *record = strip->getButtonFromAction(main->actionPodcastRecord);
    record->click();
    waitUi(440);
    check(rec->recordingState() == Recorder::Recording && main->actionPodcastConfig->isEnabled(),
          "settings available while recording");
    settings->popup({80, 100});
    settle();
    check(!quality->isEnabled() && menu->isEnabled(), "camera sizing remains available, encoder settings locked");
    settings->hide();
    menu->popup({90, 100});
    settle();
    menu->grab().save(output + "/camera-menu.png");
    auto *large = menu->findChild<QAction*>("cameraWidth36");
    check(large && large->isEnabled(), "live large preset");
    large->trigger();
    menu->hide();
    waitUi(400);
    const QRect area = globalRect(view);
    check(qAbs(cam->width() - area.width()*.36) <= 1 && area.contains(cam->geometry()),
          "large preset maps to capture bounds");
    const int lastWidth = cam->width();
    cam->grab().save(output + "/preview.png");
    mouseDrag(cam, {16, cam->height() - 16}, {-116,65});
    waitUi(340);
    check(cam->width() > lastWidth + 100 && qAbs(cam->width()*.5625 - cam->height()) <= 1,
          "corner drag changes size and preserves the 16:9 camera");
    check(rec->cameraWidthPercent() == qRound(cam->width()*100./area.width()), "drag remembers width");
    const QRect before = cam->geometry();
    mouseDrag(cam, cam->rect().center(), {-280, 145});
    waitUi(480);
    check(cam->geometry() == before.translated(-280,145) && area.contains(cam->geometry()), "body drag moves without rescaling");
    const QRect current = cam->geometry().translated(-area.topLeft());
    qInfo()<<"CHART local"<<current<<"bounds"<<area<<"transform"<<rec->mViewToVideoTransform;
    QImage image(area.size()*2, QImage::Format_RGB32);
    image.fill(Qt::white);
    QTransform scale = rec->mViewToVideoTransform;
    rec->mViewToVideoTransform = QTransform::fromScale(2, 2);
    rec->compositeCameraPreview(image);
    rec->mViewToVideoTransform = scale;
    const QPoint row = current.topLeft()*2 + QPoint(0,current.height());
    const auto left = image.pixelColor(row + QPoint(current.width()/4, 0));
    const auto right = image.pixelColor(row + QPoint(current.width()*7/4,0));
    check(left.red()>185 && left.green()<85 && right.green()>135 && right.red()<60,
            "composite has mirrored chart and correct aspect");
    int count = 0;
    for (int x=current.width()/2+2; x<current.width()*3/2-2; ++x) {
        const auto c = image.pixelColor(row+QPoint(x,0));
        count += c.red() > 235 || c.red() < 20;
    }
    check(count > current.width()*.88, "direct high resolution composite keeps sharp chart detail");
    image.copy(QRect(current.topLeft()*2, current.size()*2)).save(output + "/encoded-layer.png");
    finishVideo(strip, "camera");
    verifyCameraVideo();
    // Drive the production frame sender with a synthetic desktop. No native
    // desktop capture, microphone or webcam, even if this test fails.
    auto *cameraSwitch = strip->findChild<QAction*>("recordingCameraToggle");
    const auto savedPosition = cam->mRelativePosition;
    const auto savedWidth = cam->mWidthPercent;
    const auto savedMode = rec->mDesktopCaptureMode;
    const auto savedRect = rec->mDesktopCaptureRect;
    const auto savedPrepared = rec->mDesktopCapturePrepared;
    const auto savedSize = rec->mVideoFrameSizeAtStart;
    const auto savedFrame = rec->mLatestCapture;
    rec->mIsDesktopMode = true;
    rec->mDesktopCaptureMode = Recorder::FullScreenCapture;
    rec->mDesktopCapturePrepared = true;
    // Secondary monitor to the left, with aspect-ratio padding in the video.
    const QRect screen(-1600,-100,1600,1000);
    rec->mDesktopCaptureRect = screen;
    rec->mVideoFrameSizeAtStart = QSize(1280,720);
    rec->widgetSizeChanged(screen.size());
    rec->positionCameraPreview();
    strip->refreshSource();
    menu->popup({90,100});
    settle();
    check(cameraSwitch && cameraSwitch->isChecked() && cameraSwitch->toolTip().contains("录入视频")
          && menu->actions().first()->text()=="录入摄像头画面",
          "full screen switch explicitly records the camera");
    menu->grab().save(output+"/fullscreen-camera-menu.png");
    menu->hide();
    check(rec->cleanScreenControls().contains(cam) && rec->cleanScreenControls().contains(strip),
          "exclude native preview and recorder surfaces from screen capture");
    check(!rec->mVideoEncoder,"previous recording finalized");
    SyntheticDesktopEncoder encoder;
    QImage base(1280,720,QImage::Format_RGB32);
    base.fill(Qt::black);
    {
        QPainter desktop(&base);
        desktop.fillRect(64,0,1152,720,QColor("#e9f1fc"));
        desktop.setPen(QPen(QColor("#2258b0"),4));
        desktop.drawLine(200,480,870,250);
    }
    rec->mLatestCapture=base;
    encoder.setRecordAudio(false);
    encoder.setVideoSize(base.size());
    encoder.setFramesPerSecond(15);
    encoder.setVideoBitsPerSecond(5000000);
    encoder.setVideoFileName(output+"/desktop.mp4");
    check(encoder.start(),"start silent fullscreen camera encoder");
    rec->mVideoEncoder=&encoder;
    QList<QRect> expected;
    const auto send = [&] {
        const auto location = cam->geometry().translated(-screen.topLeft());
        const QRect target = cam->isVisible() && cam->hasFrame()
                ? QRect(QPoint(64,0)+location.topLeft()*.72,location.size()*.72) : QRect();
        for (int i=0; i<4; ++i) {
            rec->sendLatestPixmapToEncoder();
            expected << target;
        }
        check(rec->mLatestCapture == base, "camera never changes the clean source");
    };
    cam->setWidthPercent(24);
    mouseDrag(cam,cam->rect().center(), screen.topLeft() + QPoint(230,160) - cam->geometry().center());
    send();
    cam->setWidthPercent(36);
    mouseDrag(cam,cam->rect().center(),screen.bottomRight() - QPoint(340,210) - cam->geometry().center());
    send();
    cam->hide();
    send();
    cam->show();
    send();
    rec->mVideoEncoder=nullptr;
    encoder.finishPendingRecording();
    check(encoder.lastErrorMessage().isEmpty(),"finalized full-screen MP4");
    verifyDesktopVideo(expected);
    for (auto mode : {Recorder::AreaCapture, Recorder::ApplicationWindowCapture}) {
        rec->mDesktopCaptureMode = mode;
        strip->refreshSource();
        QImage test = base;
        rec->compositeCameraPreview(test);
        check(test!=base && cameraSwitch->toolTip().contains("录入视频"),
              "other desktop modes still composite the camera");
    }
    rec->mVideoFrameSizeAtStart=savedSize;
    rec->mViewToVideoTransform=scale;
    rec->mLatestCapture=savedFrame;
    rec->mDesktopCaptureRect=savedRect;
    rec->mDesktopCapturePrepared=savedPrepared;
    rec->mIsDesktopMode = false;
    rec->mDesktopCaptureMode = savedMode;
    cam->mRelativePosition = savedPosition;
    cam->setWidthPercent(savedWidth);
    rec->positionCameraPreview();
    settle();
    strip->refreshSource();
    auto *map = main->findChild<UBBoardOverview*>("ubBoardOverview");
    check(map && map->isVisible(), "map open during camera use");
    const auto corner = globalRect(map);
    const auto dest = area.bottomRight() - QPoint(14, 96) - cam->rect().bottomRight();
    mouseDrag(cam,cam->rect().center(),dest - cam->pos());
    waitUi(140);
    check(corner.intersects(globalRect(cam)) && !globalRect(map).intersects(globalRect(cam))
            && !globalRect(map).intersects(globalRect(strip)), "map avoids moved camera and recorder together");
    // Group our own separate test widgets at their window coordinates. No
    // desktop, native screen capture or live camera is used.
    auto boardShot = main->grab();
    {
        QPainter painter(&boardShot);
        for (auto *window : {static_cast<QWidget*>(cam), static_cast<QWidget*>(strip)})
            painter.drawPixmap(main->mapFromGlobal(window->mapToGlobal(QPoint())),window->grab());
    }
    boardShot.save(output+"/board-camera.png");
    mouseDrag(cam,cam->rect().center(),area.topLeft() + QPoint(75,20) - cam->pos());
    waitUi(80);
    check(globalRect(map)==corner, "map reclaims its corner when camera moves away");
    auto prev = cam->pos();
    main->move(main->pos() + QPoint(34,33));
    settle();
    check(QLineF(cam->pos(),prev + QPoint(34,33)).length()<7, "camera follows a moved board");
    sink->videoFrameChanged(QVideoFrame(source.copy(0,0,1440,1080)));
    settle();
    check(qAbs(cam->width()*.75 - cam->height())<1, "4:3 camera is not stretched");
    cam->setInteractionBounds({-1280,10,320,180});
    check(QRect(-1280,10,320,180).contains(cam->geometry()), "preview constrained to a small region on a left monitor");
    rec->cameraToggled(false);
    check(!cam->hasFrame() && !cam->isVisible(), "camera shutdown drops preview");
}

static void checkOverview(UBPodcastRecordingPalette *strip)
{
    auto *board = UBApplication::boardController;
    auto *view = board->controlView();
    auto *main = UBApplication::mainWindow;
    auto *map = main->findChild<UBBoardOverview*>("ubBoardOverview");
    auto *toggle = map ? map->findChild<QToolButton*>("ubOverviewToggle") : nullptr;
    auto *zoom = main->findChild<QWidget*>("ubBoardZoomControl");
    auto *nav = main->findChild<QWidget*>("ubBoardPageNavigationControl");
    check(map && toggle && map->isVisible() && zoom && nav, "overview present on borderless page");
    auto *settings = qobject_cast<QToolButton*>(main->boardToolBar->widgetForAction(main->actionMenu));
    auto *clear = main->findChild<QAction*>("actionClearAllPages");
    auto *fit = main->findChild<QAction*>("ubFitAllContent");
    auto *fitButton = map->findChild<QToolButton*>("ubOverviewFitAll");
    check(fitButton && fitButton->defaultAction()==fit && fitButton->accessibleName()=="查看全部内容",
          "overview exposes the original fit action by name");
    const auto actions = settings->menu()->actions();
    check(actions[0]->menu() && actions[1]==clear && actions[2]==fit && !fit->icon().isNull()
          && actions[3]->isSeparator() && actions[4]==main->actionCut, "page group organized, fit icon present");
    check(!main->findChild<QAction*>("actionHideApplication") && !main->findChild<QAction*>("actionSleep"),
          "retired actions removed");
    settings->menu()->popup({100,100});
    settle();
    settings->menu()->grab().save(output+"/board-menu.png");
    settings->menu()->hide();
    board->setWidePageSize(true);
    settle();
    check(!map->isVisible(), "16:9 fixed page hides overview");
    board->setRegularPageSize(true);
    settle();
    check(!map->isVisible(), "4:3 fixed page hides overview");
    board->setBorderlessPageSize(true);
    board->zoomRestore();
    board->centerOn({});
    waitUi(260);
    check(map->isVisible(), "returning to borderless restores overview");

    for (int w : {1660,1400,1260,980,720,560,480,1490}) {
        main->resize(w,760);
        settle();
        const auto visible = globalRect(map);
        check(fitButton->isVisible() && fitButton->width()>=29 && fitButton->x()>=64
              && fitButton->geometry().right()<toggle->x() && fitButton->geometry().bottom()<32,
              "fit has an independent target clear of title, map and collapse");
        if (w==720) map->grab().save(output+"/map-compact.png");
        check(globalRect(view).contains(visible) && !visible.intersects(globalRect(zoom))
                && !visible.intersects(globalRect(nav)) && !visible.intersects(globalRect(strip)),
                "overview fits beside zoom, page controls and recorder");
    }
    auto *scene = board->activeScene().get();
    const auto index = board->activeSceneIndex();
    QPixmap marker(410,210);
    marker.fill(QColor("#c23530"));
    auto *left = scene->addPixmap(marker, nullptr, QPointF(-1220,-420));
    marker.fill(QColor("#16986a"));
    auto *right = scene->addPixmap(marker,nullptr,QPointF(1440,410));
    settle();
    waitUi(380);
    check(left && right, "inserted two widely separated annotations");
    auto center = [&] { return view->viewportTransform().inverted().map(QRectF(view->viewport()->rect()).center()); };
    auto match = [&] {
        const auto box = map->viewportBox();
        const auto tx = map->sceneToMap();
        const auto actual = view->viewportTransform().inverted().mapRect(QRectF(view->viewport()->rect()));
        return QLineF(box.center(),tx.map(center())).length()<.02
                && qAbs(box.width() - actual.width()*tx.m11())<.1
                && QRectF(map->rect()).contains(box);
    };
    const auto firstBox = map->viewportBox();
    check(match(), "blue frame maps exact visible scene");
    auto inkCounts = [&] {
        auto small = map->grab().toImage();
        int ink=0;
        for(int y=0; y<small.height(); ++y)
            for(int x=0; x<small.width(); ++x) {
                auto c=small.pixelColor(x,y);
                if(c.red()>140 && c.green()<110 && c.blue()<110) ++ink;
            }
        return ink;
    };
    check(inkCounts()>20, "thumbnail contains offscreen content");
    map->grab().save(output+"/map.png");
    const auto beforeZoom = board->currentZoom();
    board->zoom(2.0, center());
    settle();
    check(match() && map->viewportBox().width() < firstBox.width()*.65, "zoom narrows viewport box");
    auto point = right->sceneBoundingRect().center();
    auto dest = map->sceneToMap().map(point).toPoint();
    auto *stack = UBApplication::undoStack.data();
    auto history = stack->index();
    mouseDrag(map,dest,QPoint());
    check(QLineF(map->sceneToMap().map(center()), map->sceneToMap().map(point)).length()<1.2
          && qAbs(board->currentZoom()-beforeZoom*2.)<.01,
          "overview click centers content without changing zoom");
    auto tx = map->sceneToMap();
    auto old = center();
    const QPoint delta(-20,-7);
    mouseDrag(map,map->viewportBox().center().toPoint(),delta);
    check(QLineF(tx.map(center()),tx.map(old)+delta).length()<1, "blue box follows mouse displacement");
    check(history == stack->index() && match(), "navigation never adds ink or undo entries");
    const auto tinyStart = map->viewportBox().topLeft().toPoint()+QPoint(3,4);
    const auto tinyShift = QPoint(4,1);
    const auto tinyTx = map->sceneToMap();
    const auto tinyBefore = center();
    mouseDrag(map,tinyStart,tinyShift);
    check(QLineF(tinyTx.map(center()),tinyTx.map(tinyBefore)+tinyShift).length()<1.,
          "small edge drag pans without centering on the pressed edge");
    auto panned = map->viewportBox();
    board->handScroll(-240,90);
    settle();
    check(match() && map->viewportBox()!=panned, "hand panning updates overview");
    auto pannedAgain = map->viewportBox();
    view->verticalScrollBar()->setValue(view->verticalScrollBar()->value()+210);
    settle();
    check(match() && map->viewportBox()!=pannedAgain, "wheel scrolling updates overview");
    main->grab().save(output+"/board-overview.png");
    map->setFocus();
    QKeyEvent back(QEvent::KeyPress,Qt::Key_Home,Qt::NoModifier);
    QApplication::sendEvent(map, &back);
    settle();
    check(QLineF(center(),QPointF()).length() < 2 && match(), "Home key returns to the origin");
    QKeyEvent step(QEvent::KeyPress,Qt::Key_Right,Qt::NoModifier);
    QApplication::sendEvent(map, &step);
    settle();
    check(center().x()>0 && stack->index()==history && match(), "arrow keys move the view only");
    const auto from = map->viewportBox().center();
    auto dispatch = [map](QEvent::Type type, QPointF pos, Qt::MouseButtons buttons) {
        QMouseEvent pointer(type,pos,map->mapToGlobal(pos),type==QEvent::MouseMove?Qt::NoButton:Qt::LeftButton,
                            buttons, Qt::NoModifier);
        QApplication::sendEvent(map,&pointer);
    };
    for (bool loseFocus : {true,false}) {
        map->setFocus();
        const auto original = center();
        dispatch(QEvent::MouseButtonPress,from,Qt::LeftButton);
        dispatch(QEvent::MouseMove,from+QPointF(-14,2),Qt::LeftButton);
        const auto dragged = center();
        check(QLineF(original,dragged).length()>15,"navigation drag changes position");
        if (loseFocus) {
            QEvent deactivate(QEvent::WindowDeactivate);
            QApplication::sendEvent(map,&deactivate);
        } else {
            QKeyEvent escape(QEvent::KeyPress,Qt::Key_Escape,Qt::NoModifier);
            QApplication::sendEvent(map,&escape);
        }
        dispatch(QEvent::MouseMove,from+QPointF(26,-12),Qt::NoButton);
        dispatch(QEvent::MouseButtonRelease,from+QPointF(26,-12),Qt::NoButton);
        settle();
        auto expected = loseFocus ? dragged : original;
        qInfo()<<"NAV LOST CONTACT drift"<<loseFocus<<QLineF(expected,center()).length();
        check(QLineF(expected,center()).length()<2 && history==stack->index(),
              loseFocus ? "losing window focus ends map drag" : "escape restores position and ends map drag");
    }
    toggle->click();
    settle();
    check(map->width()<50 && map->isVisible() && map->viewportBox().isEmpty()
          && !fitButton->isVisible(), "collapse leaves only the small opener");
    map->grab().save(output+"/collapsed.png");
    board->addScene();
    board->setBorderlessPageSize(true);
    settle();
    check(map->width()<50, "collapse persists across pages");
    toggle->click();
    waitUi(260);
    check(map->width()>130 && match() && !inkCounts(), "new blank page has no previous thumbnail");
    board->setActiveDocumentScene(index);
    waitUi(320);
    check(inkCounts()>20 && match(), "return to first page restores overview");
    board->centerOn(QPointF(20570,-15010));
    waitUi(220);
    check(match() && QRectF(map->rect()).contains(map->sceneToMap().map(QPointF(-1220,-420))),
            "distant empty view and all notes share the overview");
    map->grab().save(output+"/distant-map.png");
    const int beforeFit = UBApplication::undoStack->index();
    main->activateWindow();
    fitButton->setFocus();
    settle();
    fitButton->click();
    waitUi(180);
    const QRectF fitted = view->viewportTransform().mapRect(scene->annotationsBoundingRect());
    qInfo()<<"FIT viewport"<<view->viewport()->rect()<<"bounds"<<fitted<<"match"<<match()
           <<"history"<<beforeFit<<stack->index()<<"focus"<<QApplication::focusWidget();
    check(QRectF(view->viewport()->rect()).contains(fitted) && match()
            && beforeFit==UBApplication::undoStack->index() && view->hasFocus(),
          "fit from a distant view reveals the notes, updates blue frame and returns focus without editing");
    map->grab().save(output+"/fit-map.png");
}

static void checkControls()
{
    auto *board = UBApplication::boardController;
    auto *main = UBApplication::mainWindow;
    auto *rec = Recorder::instance();
    UBApplication::applicationController->showBoard();
    board->paletteManager()->tipsPalette()->hide();
    main->showNormal();
    main->setGeometry(12, 38, 1490, 800);
    board->addScene();
    board->setBorderlessPageSize(true);
    board->activeScene()->addText("Recording 1", QPointF(100, 100));
    rec->selectAudioSourceMode(Recorder::NoAudio);
    rec->videoSizeActions().last()->setChecked(true);
    const auto mode = qEnvironmentVariable("OPENBOARD_AUDIT_CASE");
    if (mode == "restart")
        main->actionPodcastRecord->trigger();
    else
        main->actionPodcast->trigger();
    settle();
    UBPodcastRecordingPalette *strip = nullptr;
    for (auto *w : QApplication::topLevelWidgets())
        if (auto *s = qobject_cast<UBPodcastRecordingPalette*>(w)) strip = s;
    check(strip && strip->isVisible(), "recording action opens controls");
    if (mode == "privacy") {
        // This fixture uses the real preview but no capture device.
        strip->cameraToggled(false);
        UBCameraPreviewWindow *cam = nullptr;
        for (auto *w : QApplication::topLevelWidgets())
            if (auto *window = qobject_cast<UBCameraPreviewWindow*>(w)) cam = window;
        auto *camera = strip->findChild<QAction*>("recordingCameraToggle");
        check(cam && camera && !cam->isCameraActive(),"no hardware used in preview dismissal check");
        cam->show();
        strip->setCameraChecked(true);
        waitUi(120);
        check(cam->isVisible() && camera->isChecked(), "preview active while controls are open");
        main->actionPodcast->trigger();
        waitUi(100);
        qInfo()<<"IDLE CAMERA after closing strip"<<strip->isVisible()<<cam->isVisible()<<camera->isChecked();
        check(!strip->isVisible() && !cam->isVisible() && !camera->isChecked(),
              "dismissing idle controls releases the preview and resets its switch");
        main->actionPodcast->trigger();
        waitUi(70);
        check(strip->isVisible() && !cam->isVisible() && !camera->isChecked(),
              "reopening idle controls never restarts a camera");
        return;
    }
    if (mode == "modal") {
        auto *record = strip->getButtonFromAction(main->actionPodcastRecord);
        record->click();
        waitUi(480);
        check(rec->recordingState()==Recorder::Recording, "silent board recording for modal recovery");
        bool restored = true;
        for (int step=0; step<2; ++step) {
            if (step) strip->getButtonFromAction(main->actionPodcastPause)->click();
            QDialog settings(main);
            settings.setModal(true);
            settings.show();
            QDialog nested(&settings);
            nested.setModal(true);
            if (step) nested.show();
            waitUi(60);
            strip->hide();
            waitUi(90);
            check(!strip->isVisible(), "no palette forced over an active modal");
            if (step) {
                nested.reject();
                waitUi(90);
                check(!strip->isVisible(), "inner dialog dismissal respects the outer modal");
            }
            settings.reject();
            waitUi(250);
            qInfo()<<"MODAL after dismissal"<<step<<strip->isVisible()<<main->actionPodcast->isChecked();
            restored &= strip->isVisible() && main->actionPodcast->isChecked();
            if (!strip->isVisible()) rec->toggleRecordingPalette(true);
        }
        finishVideo(strip,"modal");
        check(restored, "record and pause controls return after the last modal closes");
        return;
    }
    if (mode == "restart") {
        waitUi(530);
        auto *restart = strip->findChild<QAction*>("actionPodcastRestart");
        check(restart && restart->isEnabled() && rec->recordingState()==Recorder::Recording,
              "shortcut starts without opening controls first");
        for (const auto choice : {QMessageBox::Cancel, QMessageBox::Yes}) {
            bool confirmed = false;
            QTimer choose;
            QObject::connect(&choose, &QTimer::timeout, [&] {
                auto *dialog = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
                if (!dialog || dialog->objectName()!="restartRecordingConfirmation") return;
                choose.stop();
                confirmed = rec->recordingState() == Recorder::Paused;
                dialog->button(choice)->click();
            });
            choose.start(30);
            restart->trigger();
            for (int t=0;t<60 && rec->recordingState()!=Recorder::Recording;++t) waitUi(60);
            waitUi(360);
            check(confirmed && rec->recordingState()==Recorder::Recording && strip->isVisible()
                  && main->actionPodcastRecord->isChecked() && !main->actionPodcastPause->isChecked(),
                  choice==QMessageBox::Yes ? "confirmed restart restores active controls" : "cancel resumes with controls");
        }
        finishVideo(strip,"restart");
        return;
    }
    if (qEnvironmentVariable("OPENBOARD_AUDIT_CASE") == "map") {
        checkOverview(strip);
        return;
    }
    if (qEnvironmentVariable("OPENBOARD_AUDIT_CASE") == "camera") {
        UBRecordingControlsTest::checkCamera(strip);
        return;
    }
    auto *record = strip->getButtonFromAction(main->actionPodcastRecord);
    auto *pause = strip->getButtonFromAction(main->actionPodcastPause);
    auto *timer = strip->findChild<QLabel*>("recordingElapsed");
    auto *view = board->controlView();
    check(record && pause && timer && record->isEnabled(), "ready buttons and time available");
    record->click();
    waitUi(1080);
    check(rec->recordingState() == Recorder::Recording && strip->isVisible(), "first recording active");
    finishVideo(strip, "first");
    auto ready = strip->isVisible() && record->isEnabled() && timer->text() == "00:00";
    board->activeScene()->addText("Recording 2", QPointF(200, 200));
    record->click();
    waitUi(300);
    check(rec->recordingState() == Recorder::Recording, "immediate second recording starts");
    main->actionPodcast->trigger();
    settle();
    const bool shown = strip->isVisible() && main->actionPodcast->isChecked();
    rec->toggleRecordingPalette(true);
    pause->click();
    settle();
    check(rec->recordingState() == Recorder::Paused, "pause from controls");
    strip->hide();
    waitUi(180);
    const bool restored = strip->isVisible();
    rec->toggleRecordingPalette(true);
    main->move(89, 145);
    settle();
    const bool follows = globalRect(view).contains(globalRect(strip))
            && globalRect(view).bottom() - globalRect(strip).bottom() < 48;
    strip->move(-4000, -4000);
    pause->click();
    waitUi(340);
    const bool returned = globalRect(view).contains(globalRect(strip));
    qInfo() << "RECOVERY ready / active / paused / moved / returned" << ready << shown << restored << follows << returned;
    finishVideo(strip, "second", true);
    check(ready && shown && restored && follows && returned, "controls remain reachable after save, toolbar toggle, hide, move and resume");
    main->actionPodcast->trigger();
    settle();
    check(!strip->isVisible(), "idle user can close controls");
}

static void ready()
{
    if (QThread::currentThread()->loopLevel()==0 || !UBApplication::boardController ||
            !UBApplication::boardController->activeScene()) { QTimer::singleShot(100,qApp,ready); return; }
    try { output = qEnvironmentVariable("OPENBOARD_AUDIT_DIR"); checkControls(); std::_Exit(0); }
    catch(const std::exception &e) { std::cerr << e.what() << std::endl; std::_Exit(1); }
}

int main(int argc, char** argv)
{
    if (qEnvironmentVariable("QT_QPA_PLATFORM")!="offscreen") return 2;
    if (!QFile::exists("tests/input/offscreen-board.json") || qEnvironmentVariable("OPENBOARD_AUDIT_DIR").isEmpty()) return 2;
    qputenv("QT_QPA_PLATFORM", "offscreen:configfile=tests/input/offscreen-board.json");
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    Q_INIT_RESOURCE(OpenBoard);
    UBApplication app("OpenBoard-controls-test",argc,argv);
    QFontDatabase::addApplicationFont("C:/Windows/Fonts/msyh.ttc");
    QApplication::setFont(QFont("Microsoft YaHei UI",9));
    const auto profile=qEnvironmentVariable("OPENBOARD_PASTE_TEST_PROFILE");
    if(profile.isEmpty() || QDir::cleanPath(UBSettings::userDataDirectory())!=QDir::cleanPath(profile)) return 2;
    UBSettings::settings()->appStartupHintsEnabled->setBool(false);
    UBSettings::settings()->appStartupBehavior->set(UBSettings::ShowDocumentHistory);
    QTimer::singleShot(400,qApp,ready);
    QTimer::singleShot(50000,qApp,[]{std::_Exit(4);});
    return app.exec("");
}
