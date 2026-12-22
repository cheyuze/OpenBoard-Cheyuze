// Real offscreen board -> production silent H.264 recorder -> decoded MP4.
// Nothing on the desktop is captured; the two synthetic markers are the lesson.
#define main oldPasteMain
#define runTests oldPasteTests
#define runWhenReady oldPasteReady
#include "paste_position_native.cpp"
#undef main
#undef runTests
#undef runWhenReady
#include "podcast/UBPodcastController.h"

static void waitFrames(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

static void testRecording()
{
    auto *board = UBApplication::boardController;
    UBApplication::applicationController->showBoard();
    board->paletteManager()->tipsPalette()->hide();
    UBApplication::mainWindow->resize(1240, 880);
    board->addScene();
    board->setBorderlessPageSize(true);
    auto scene = board->activeScene();
    auto *view = board->controlView();
    auto *rec = UBPodcastController::instance();
    rec->selectAudioSourceMode(UBPodcastController::NoAudio);
    rec->videoSizeActions().last()->setChecked(true);
    settle();
    view->setSceneRect(-10000, -10000, 20000, 20000);
    view->resetTransform();
    view->centerOn(2000, -1000);
    settle();
    const int w = view->viewport()->width(), h = view->viewport()->height();
    const QPointF red = view->mapToScene(QPoint(w * 2 / 5, h * 2 / 3));
    QPixmap block(48, 48);
    block.fill(QColor(215, 15, 20));
    scene->addPixmap(block, nullptr, red);
    block.fill(QColor(20, 40, 235));
    auto *blue = scene->addPixmap(block, nullptr, view->mapToScene(QPoint(w * 3 / 4, h * 3 / 5)));
    scene->deselectAllItems();
    settle();
    QCursor::setPos(view->viewport()->mapToGlobal(QPoint(-60, -60)));
    rec->start();
    check(rec->recordingState() == UBPodcastController::Recording, "silent recording started");
    auto *enc = rec->findChild<UBAbstractVideoEncoder*>();
    check(enc && !enc->videoFileName().isEmpty(), "production encoder is active");
    // Keep the MP4 inside the test profile instead of opening the Save As dialog.
    QObject::disconnect(enc, SIGNAL(encodingFinished(bool)), rec, SLOT(encodingFinished(bool)));
    const auto size = enc->videoSize();
    QVector<QPointF> positions;
    auto mark = [&] {
        const qreal scale = qMin(qreal(size.width()) / view->width(), qreal(size.height()) / view->height());
        QPointF p = view->viewportTransform().map(red) * scale;
        p += QPointF((size.width() - view->width()*scale)/2, (size.height() - view->height()*scale)/2);
        p = QPointF(p.x()*320/size.width(), p.y()*180/size.height());
        std::cout << "Expected red center " << p.x() << "," << p.y() << std::endl;
        positions.append(p);
    };
    mark();
    waitFrames(300);
    auto *vertical = view->verticalScrollBar();
    vertical->setSingleStep(h/12);
    auto center = view->viewport()->rect().center();
    QWheelEvent wheel(center, view->viewport()->mapToGlobal(center), QPoint(), QPoint(0,-120),
                      Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(view->viewport(), &wheel);
    mark();
    check(positions[0].y() - positions[1].y() > 10, "wheel scrolled the actual control view");
    waitFrames(260); // No item changed. The cursor-only capture tick must still update.
    blue->moveBy(24, 10); // Dirty region far from the red marker, as with a new pen stroke.
    waitFrames(220);
    // Use an odd-sized, tall window during capture. The zoom factor should
    // stay constant, but the visible area must adapt, without stale pixels.
    const auto normalSize=UBApplication::mainWindow->size();
    auto focus=[&] { return view->viewportTransform().inverted().map(
                QPointF(view->viewport()->width()/2.,view->viewport()->height()/2.)); };
    const auto focusBefore=focus();
    for (const auto s : {QSize(813,903),normalSize}) {
        UBApplication::mainWindow->resize(s);
        settle();
        check(QLineF(focusBefore,focus()).length()<2,"resizing while recording keeps board center");
        mark();
        waitFrames(300);
    }
    auto *horizontal = view->horizontalScrollBar();
    horizontal->setValue(horizontal->value() - w/6);
    blue->moveBy(-36, 0);
    mark();
    waitFrames(230);
    board->handScroll(-w/10, 0);
    mark();
    waitFrames(200);
    view->scale(1.35, 1.35);
    view->centerOn(red);
    mark();
    waitFrames(230);
    vertical->setValue(vertical->value() - h/5);
    mark();
    rec->pause(); // No event loop tick before pause.
    check(rec->recordingState() == UBPodcastController::Paused, "paused");
    horizontal->setValue(horizontal->value() + w/5);
    waitFrames(100);
    rec->unpause();
    mark();
    waitFrames(240);
    vertical->setValue(vertical->value() + h/7);
    mark();
    rec->stop(); // The final frame must use the last viewport even with no more pen input.
    enc->finishPendingRecording();
    check(enc->lastErrorMessage().isEmpty(), "MP4 finalized");
    const auto path = QDir(qEnvironmentVariable("OPENBOARD_PASTE_TEST_PROFILE")).filePath("viewport.mp4");
    check(QFile::rename(enc->videoFileName(), path), "saved isolated MP4");
    std::cout << "Saved: " << path.toUtf8().constData() << std::endl;
    QProcess decoder;
    decoder.start("ffmpeg", {"-v","error","-xerror","-i",path,"-vf","scale=320:180",
                             "-fps_mode","passthrough","-pix_fmt","rgb24","-f","rawvideo","pipe:1"});
    check(decoder.waitForFinished(20000) && decoder.exitCode()==0, "decoded MP4");
    const auto rgb = decoder.readAllStandardOutput();
    constexpr int bytes = 320*180*3;
    check(rgb.size() >= 10*bytes && rgb.size()%bytes == 0, "valid video frames");
    int last = -1;
    bool sawPartialUpdate = false;
    for (int n=0; n<rgb.size()/bytes; ++n) {
        const auto *frame = reinterpret_cast<const uchar*>(rgb.constData()+n*bytes);
        QRect bounds, blueBounds;
        for (int y=0; y<180; ++y)
            for (int x=0; x<320; ++x) {
                const uchar *p = frame+3*(320*y+x);
                if (p[0]>155 && p[1]<80 && p[2]<85) bounds |= QRect(x,y,1,1);
                if (p[2]>155 && p[0]<80 && p[1]<110) blueBounds |= QRect(x,y,1,1);
            }
        if (bounds.isEmpty() || bounds.width()>30 || bounds.height()>30)
            throw std::runtime_error("missing or duplicated marker in MP4 frame "+std::to_string(n));
        if (last+1<positions.size() && QLineF(bounds.center(),positions[last+1]).length()<3) {
            ++last;
            std::cout << "Frame " << n << " matched position " << last << std::endl;
        } else if (last<0 || QLineF(bounds.center(),positions[last]).length()>=3) {
            std::cerr << "Frame " << n << " marker at " << bounds.center().x() << "," << bounds.center().y() << std::endl;
            throw std::runtime_error("stale frame, skipped viewport or mixed coordinates");
        }
        // While the red marker stays at the scrolled position, the other item
        // moves by itself. Its old copy should not survive in the encoded frame.
        if (last == 1 && blueBounds.center().x() >= 244 && blueBounds.width() <= 16)
            sawPartialUpdate = true;
    }
    check(sawPartialUpdate, "local content change after scroll reached the MP4 without a stale copy");
    check(last == positions.size()-1, "wheel, partial repaint, pan, hand tool, zoom, pause, resume and immediate stop reached the MP4");
}

static void ready()
{
    if (QThread::currentThread()->loopLevel()==0 || !UBApplication::boardController ||
            !UBApplication::boardController->activeScene()) { QTimer::singleShot(100,qApp,ready); return; }
    try { testRecording(); std::_Exit(0); }
    catch(const std::exception &e) { std::cerr << e.what() << std::endl; std::_Exit(1); }
}

int main(int argc, char** argv)
{
    if (qEnvironmentVariable("QT_QPA_PLATFORM")!="offscreen") return 2;
    Q_INIT_RESOURCE(OpenBoard);
    UBApplication app("OpenBoard-viewport-test",argc,argv);
    QFontDatabase::addApplicationFont("C:/Windows/Fonts/msyh.ttc");
    QApplication::setFont(QFont("Microsoft YaHei UI",9));
    const auto profile=qEnvironmentVariable("OPENBOARD_PASTE_TEST_PROFILE");
    if(profile.isEmpty() || QDir::cleanPath(UBSettings::userDataDirectory())!=QDir::cleanPath(profile)) return 2;
    UBSettings::settings()->appStartupHintsEnabled->setBool(false);
    UBSettings::settings()->appStartupBehavior->set(UBSettings::ShowDocumentHistory);
    QTimer::singleShot(400,qApp,ready);
    QTimer::singleShot(30000,qApp,[]{std::_Exit(4);});
    return app.exec("");
}
