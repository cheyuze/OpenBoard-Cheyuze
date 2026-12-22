#define main previousPasteMain
#define runTests previousPasteTests
#define runWhenReady previousPasteReady
#include "paste_position_native.cpp"
#undef main
#undef runTests
#undef runWhenReady
#include "podcast/UBPodcastController.h"
#include "podcast/UBPodcastRecordingPalette.h"
#include "adaptors/UBSvgSubsetAdaptor.h"

static QString output;
static QImage lesson()
{
    QImage sample(2240, 1120, QImage::Format_RGB32);
    sample.fill(QColor("#f6f9ff"));
    QPainter paint(&sample);
    paint.setRenderHint(QPainter::Antialiasing);
    paint.setPen(QColor("#142f4d"));
    paint.setFont(QFont("Microsoft YaHei", 52, QFont::DemiBold));
    paint.drawText(110, 170, QStringLiteral("例 3    相似三角形"));
    paint.setFont(QFont("Microsoft YaHei", 44));
    paint.drawText(110, 300, QStringLiteral("如图，DE ∥ BC，AD = 3，DB = 2，DE = 6，求 BC 的长度。"));
    paint.setPen(QPen(QColor("#314762"), 8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    paint.drawPolygon(QPolygonF{{940,410},{660,950},{1600,950}});
    paint.setPen(QPen(QColor("#146ccc"), 10));
    paint.drawLine(772,734,1336,734);
    paint.setPen(QColor("#142f4d"));
    paint.drawText(870,423,"A"); paint.drawText(594,987,"B"); paint.drawText(1625,987,"C");
    paint.drawText(688,741,"D"); paint.drawText(1374,741,"E");
    return sample;
}

static void snapshot(QString name)
{
    settle();
    auto *main = UBApplication::mainWindow;
    QPixmap shot = main->grab();
    check(shot.save(output + "/" + name + ".png"), "saved full client UI evidence");
    std::cout << "AUDIT " << name.toStdString() << " " << main->width() << "x" << main->height() << std::endl;
}

static void keyToView(UBBoardView* view, int key, Qt::KeyboardModifiers mods=Qt::NoModifier)
{
    for (auto type : {QEvent::KeyPress,QEvent::KeyRelease}) {
        QKeyEvent event(type,key,mods);
        QApplication::sendEvent(view->viewport(),&event);
    }
    settle();
}

static void draw(UBBoardView* view, QPointF from, QPointF to, bool tablet=false)
{
    const QPointingDevice pen("synthetic pen",745,QInputDevice::DeviceType::Stylus,
        QPointingDevice::PointerType::Pen, QInputDevice::Capability::Position|QInputDevice::Capability::Pressure,1,1);
    auto* port=view->viewport();
    auto* window=port->window()->windowHandle();
    for (int i=0;i<=8;++i) {
        QPointF local = from+(to-from)*(i/8.);
        QPointF global = port->mapToGlobal(local);
        const auto buttons=i==8?Qt::NoButton:Qt::LeftButton;
        const auto button=(i==0 || i==8) ? Qt::LeftButton:Qt::NoButton;
        if (tablet) {
            QTabletEvent e(i==0?QEvent::TabletPress:i==8?QEvent::TabletRelease:QEvent::TabletMove,
                &pen,local,global,i==8?0:.8,0,0,0,0,0,Qt::NoModifier,button,buttons);
            QApplication::sendEvent(port,&e);
        } else {
            QMouseEvent e(i==0?QEvent::MouseButtonPress:i==8?QEvent::MouseButtonRelease:QEvent::MouseMove,
               window->mapFromGlobal(global),global,button,buttons,Qt::NoModifier);
            QApplication::sendEvent(window,&e);
        }
    }
    settle();
}

static QWidget* preview(UBBoardView* view)
{
    return view->viewport()->findChild<QWidget*>("ubImagePastePreview");
}

static void quickTest(UBBoardController* board)
{
    auto* view=board->controlView();
    auto scene=board->activeScene();
    auto* stack=UBApplication::undoStack.data();
    auto* tools=UBDrawingController::drawingController();
    auto* port=view->viewport();
    UBApplication::mainWindow->activateWindow();
    view->setFocus();settle();
    const auto first=stack->index();
    const auto frame=lesson();
    const auto center=QPointF(port->rect().center());
    movePointer(port,center);
    QApplication::clipboard()->setImage(frame);
    keyToView(view,Qt::Key_V,Qt::ControlModifier);
    check(preview(view)&&preview(view)->isVisible()&&pictures(scene).size()==1,"Ctrl+V shows one non-modal teacher-side adjustment frame");
    auto* item=pictures(scene).front();
    auto rect = [&]{return view->viewportTransform().mapRect(item->sceneBoundingRect());};
    auto grip = [&]{return QPointF(rect().center().x(),rect().top()-19);};
    check(item->pixmap().size()==frame.size(),"source pixels remain intact");
    check(rect().width()<=.75*port->width()&&rect().height()<=.55*port->height(),"initial dimensions respect both caps");
    check(QLineF(center,rect().center()).length()<.01,"paste stays centered at unconstrained pointer");
    auto original=rect();
    draw(view,grip(),grip()+QPointF(80,36));
    check(QLineF(original.center()+QPointF(80,36),rect().center()).length()<2,"real window-routed grip drag moves without ink");
    auto moved=rect();
    draw(view,moved.topLeft(),moved.topLeft()+QPointF(120,60));
    check(rect().width()<moved.width()-105&&QLineF(moved.bottomRight(),rect().bottomRight()).length()<1,
        "corner resizes from its opposite point");
    check(qAbs(rect().width()/rect().height()-moved.width()/moved.height())<.001,"drag preserves aspect ratio");
    check(stack->index()==first+1&&tools->stylusTool()==UBStylusTool::Pen,"placement and adjustments cost exactly one undo and retain the pen");
    const auto final=rect();
    snapshot("05-adjusted");
    draw(view,rect().center()-QPointF(60,36),rect().center()+QPointF(64,38));
    std::cout<<"AUDIT after mouse: preview="<<(preview(view)!=nullptr)<<" index delta="<<stack->index()-first
             <<" images="<<pictures(scene).size()<<" rect stable="<<(rect()==final)<<" pen="<<(tools->stylusTool()==UBStylusTool::Pen)<<std::endl;
    snapshot("06-ink");
    check(!preview(view)&&stack->index()==first+2&&pictures(scene).size()==1&&rect()==final,
        "first normal stroke falls through without moving the picture");
    keyToView(view,Qt::Key_Z,Qt::ControlModifier);
    check(pictures(scene).size()==1&&rect()==final&&stack->index()==first+1,"Ctrl+Z removes ink, not the adjusted picture");
    board->undo();
    check(pictures(scene).isEmpty(),"next undo removes paste including its adjustments");
    board->redo();settle();
    check(pictures(scene).size()==1&&rect()==final&&!preview(view),"redo recovers final placement without reviving the frame");
    UBSvgSubsetAdaptor::persistScene(board->selectedDocument(),scene,board->activeSceneIndex());
    auto restored=UBSvgSubsetAdaptor::loadScene(board->selectedDocument(),board->activeSceneIndex());
    const auto saved=pictures(restored);
    check(saved.size()==1&&saved.front()->pixmap().size()==frame.size(),"save and reopen retain original pixel size");
    check(QLineF(saved.front()->sceneBoundingRect().center(),item->sceneBoundingRect().center()).length()<.1
          &&qAbs(saved.front()->sceneBoundingRect().width()-item->sceneBoundingRect().width())<.1,
        "save and reopen preserve position and scale");
    const auto index=stack->index();
    movePointer(port,center);
    item=pasteImage(board,frame);settle();
    draw(view,grip(),grip()-QPointF(62,20),true);
    check(QLineF(rect().center(),center-QPointF(62,20)).length()<2,"stylus can move pasted image without stray lines");
    keyToView(view,Qt::Key_Escape);
    check(!preview(view)&&pictures(scene).size()==1&&stack->index()==index,"Escape after adjusting removes just this paste");
    keyToView(view,Qt::Key_Escape);
    check(pictures(scene).size()==1&&stack->index()==index,"second Escape cannot undo older work");

    UBSettings::settings()->boardUseHighResTabletEvent->setBool(true);
    movePointer(port,center);
    item=pasteImage(board,frame);settle();
    const auto pasting=stack->index();
    draw(view,center-QPointF(50,10),center+QPointF(50,46),true);
    check(!preview(view)&&stack->index()==pasting+1&&pictures(scene).size()==2,"first tablet stroke dispatched after paste");
    board->undo();board->undo();
    for (auto corner:{QPointF(2,2),QPointF(port->width()-2,2),QPointF(2,port->height()-2),QPointF(port->width()-2,port->height()-2)}) {
        movePointer(port,corner);
        item=pasteImage(board,frame);settle();
        check(rect().left()>=12&&rect().right()<port->width()-10&&grip().y()>12&&rect().bottom()<port->height()-59,
              "four edge anchors keep every handle and grip reachable above controls");
        keyToView(view,Qt::Key_Escape);
    }
    check(pictures(scene).size()==1,"no orphan after repeated Escape");
    movePointer(port,center);
    item=pasteImage(board,frame);settle();
    keyToView(view,Qt::Key_Return);
    check(!preview(view)&&pictures(scene).size()==2,"Enter accepts placement without starting a stroke");
    item=pasteImage(board,frame);settle();
    board->undo();settle();
    keyToView(view,Qt::Key_Escape);
    check(!preview(view)&&pictures(scene).size()==2,"undo while active disarms the old Escape action");
    item=pasteImage(board,frame);settle();
    board->addScene();settle();keyToView(view,Qt::Key_Escape);
    check(!preview(view)&&pictures(scene).size()==3&&pictures(board->activeScene()).isEmpty(),
          "switching pages finishes placement and cannot undo another page");
    std::cout << "PASS " << checks << " quick paste checks" << std::endl;
}

static void broaderAudit(UBBoardController* board)
{
    auto* view=board->controlView();
    auto* main=UBApplication::mainWindow;
    QWidget* port=view->viewport();
    const auto scene=board->activeScene();
    // No manual scene rect or resetTransform: actual default view, real wheel panning.
    board->addScene();
    board->setBorderlessPageSize(true);
    board->zoomRestore();
    main->resize(1366,768);settle();
    auto lessonScene=board->activeScene();
    const auto center=[&]{ return view->mapToScene(port->rect().center()); };
    auto* y=view->verticalScrollBar();
    for (int i=0;i<10;++i) {
        auto pos=port->rect().center();
        QWheelEvent e(pos,port->mapToGlobal(pos),QPoint(),QPoint(0,-120),
                        Qt::NoButton,Qt::NoModifier,Qt::NoScrollPhase,false);
        QApplication::sendEvent(port,&e);
    }
    settle();
    const auto panned=center();
    const auto mark = [&](QString name) {
        std::cout<<"AUDIT "<<name.toStdString()<<" center="<<center().x()<<","<<center().y()
                <<" scrollY="<<y->value()<<" zoom="<<view->viewportTransform().m11()
                <<" objects="<<pictures(lessonScene).size()<<" history="<<UBApplication::undoStack->index()<<std::endl;
        snapshot(name);
    };
    movePointer(port,port->rect().center());
    auto* image=pasteImage(board,lesson().scaledToWidth(440,Qt::SmoothTransformation));
    keyToView(view,Qt::Key_Return);
    const auto coords=image->sceneBoundingRect();
    mark("07-panned");
    main->resize(1100,720);settle();
    mark("08-resized");
    const bool visibleAfterResize=QRectF(port->rect()).intersects(view->viewportTransform().mapRect(coords));
    std::cout<<"AUDIT resize displacement="<<QLineF(center(),panned).length()
             <<" pictureVisible="<<visibleAfterResize<<" coordsChanged="<<(coords!=image->sceneBoundingRect())<<std::endl;
    view->centerOn(panned);settle();
    board->previousScene();settle();board->nextScene();settle();
    mark("09-revisited");
    std::cout<<"AUDIT page-return displacement="<<QLineF(center(),panned).length()
             <<" pictureVisible="<<QRectF(port->rect()).intersects(view->viewportTransform().mapRect(coords))
             <<" undo="<<UBApplication::undoStack->canUndo()<<std::endl;

    auto* lower=main->findChild<QWidget*>("ubBoardPageNavigationControl");
    auto* zoom=main->findChild<QWidget*>("ubBoardZoomControl");
    auto* undo=main->findChild<QWidget*>("ubBoardUndoRedoControl");
    check(lower&&zoom&&undo,"bottom controls located");
    for (int w : {1440,1366,1024,854,800,768,720}) {
        main->resize(w,660);settle();
        auto overlap=lower->geometry().intersected(zoom->geometry());
        auto left=lower->geometry().intersected(undo->geometry());
        std::cout<<"AUDIT width="<<main->width()<<" nav x zoom="<<overlap.width()
                 <<" nav x undo="<<left.width()<<"px"<<std::endl;
        if(w==800||w==720||w==1366) snapshot("10-window-"+QString::number(w));
    }
    main->resize(1520,865);settle();
    auto* doc=board->selectedDocument().get();
    std::cout<<"AUDIT local="<<doc->documentDate().toString("yyyy-MM-dd HH:mm").toStdString()
             <<" history="<<doc->documentDateLittleEndian().toStdString()
             <<" update="<<doc->documentUpdatedAtLittleEndian().toStdString()<<std::endl;
    UBApplication::applicationController->showDocument();
    settle();
    QEventLoop loop;QTimer::singleShot(600,&loop,&QEventLoop::quit);loop.exec();
    snapshot("11-document");
    UBApplication::applicationController->showBoard();settle();
    board->paletteManager()->tipsPalette()->hide();
    auto* rec=UBPodcastController::instance();
    rec->toggleRecordingPalette(true);settle();
    for(auto* widget:QApplication::topLevelWidgets()) {
        if (widget->isVisible()&&qobject_cast<UBPodcastRecordingPalette*>(widget)) {
            check(widget->grab().save(output+"/12-record-strip.png"),"captured recorder controls");
            std::cout<<"AUDIT palette x="<<widget->x()<<" y="<<widget->y()<<" w="<<widget->width()
                     <<" h="<<widget->height()<<std::endl;
        }
    }
    rec->toggleRecordingPalette(false);
    std::cout<<"PASS completed broad workflow observations"<<std::endl;
}

static void mp4Test(UBBoardController* board)
{
    auto* view=board->controlView();
    auto* port=view->viewport();
    auto* rec=UBPodcastController::instance();
    rec->selectAudioSourceMode(UBPodcastController::NoAudio);
    rec->videoSizeActions().last()->setChecked(true);
    auto wait=[](int ms){QEventLoop loop;QTimer::singleShot(ms,&loop,&QEventLoop::quit);loop.exec();};
    QImage tile(300,150,QImage::Format_RGB32);
    tile.fill(QColor(195,20,16));
    QPointF center=port->rect().center();
    movePointer(port,center);
    auto* item=pasteImage(board,tile);
    settle();
    qInfo()<<"AUDIT visible"<<view->mapToScene(port->rect()).boundingRect()<<"scene"<<board->activeScene()->sceneRect();
    QObject::connect(board->activeScene().get(),&QGraphicsScene::changed,view,[](const QList<QRectF>& damage){
        qInfo()<<"AUDIT changed"<<damage.mid(0,4);
    });
    QObject::connect(view,&UBBoardView::painted,view,[](QRectF damage){qInfo()<<"AUDIT painted"<<damage;});
    QCursor::setPos(port->mapToGlobal(QPoint(-80,-80)));
    rec->start();
    auto* enc=rec->findChild<UBAbstractVideoEncoder*>();
    check(enc&&rec->recordingState()==UBPodcastController::Recording,"silent board recording starts during quick placement");
    QObject::disconnect(enc,SIGNAL(encodingFinished(bool)),rec,SLOT(encodingFinished(bool)));
    wait(420);
    check(preview(view)&&preview(view)->isVisible(),"teacher adjustment frame remains on screen during recording");
    auto r=view->viewportTransform().mapRect(item->sceneBoundingRect());
    snapshot("13-teacher");
    auto start=QPointF(r.center().x(),r.top()-19);
    draw(view,start,start-QPointF(220,0));
    wait(380);
    draw(view,center-QPointF(270,15),center-QPointF(180,-10));
    wait(310);
    rec->pause();wait(160);rec->unpause();wait(290);
    rec->stop();enc->finishPendingRecording();
    check(enc->lastErrorMessage().isEmpty(),"video closes without errors");
    auto path=output+"/placement.mp4";
    check(QFile::rename(enc->videoFileName(),path),"MP4 retained in test output");
    QProcess decoder;
    decoder.start("ffmpeg",{"-v","error","-xerror","-i",path,"-vf","scale=960:540","-fps_mode","passthrough",
                             "-pix_fmt","rgb24","-f","rawvideo","pipe:1"});
    check(decoder.waitForFinished(25000)&&decoder.exitCode()==0,"decoded full placement MP4");
    auto rgb=decoder.readAllStandardOutput();
    constexpr int bytes=960*540*3;
    check(rgb.size()>=10*bytes&&rgb.size()%bytes==0,"MP4 contains complete video frames");
    int before=0,after=0,maxBlue=0,ink=0;
    for (int n=0;n<rgb.size()/bytes;++n) {
        const auto* data=reinterpret_cast<const uchar*>(rgb.constData()+n*bytes);
        QRect red; int blue=0,black=0;
        for (int y=12;y<528;++y) for(int x=0;x<960;++x) {
            auto* p=data+3*(y*960+x);
            if (p[0]>140&&p[1]<80&&p[2]<80) red |= QRect(x,y,1,1);
            if (p[2]>135&&p[2]>p[0]+65&&p[2]>p[1]+38) ++blue;
            if (p[0]<65&&p[1]<65&&p[2]<65) ++black;
        }
        maxBlue=qMax(maxBlue,blue);
        if (red.isEmpty() || red.width()>220) {
            QImage still(data,960,540,960*3,QImage::Format_RGB888);
            still.save(output+"/recording-mismatch.png");
            throw std::runtime_error("missing or repeated paste image: frame "+std::to_string(n));
        }
        if (qAbs(red.center().x()-480)<4) ++before;
        if (qAbs(red.center().x()-325)<4) { ++after;ink=qMax(ink,black); }
        if (n==0 || n==rgb.size()/bytes-1) {
            QImage still(data,960,540,960*3,QImage::Format_RGB888);
            check(still.save(output+(n?"/15-recorded-last.png":"/14-recorded-first.png")),"decoded MP4 evidence");
        }
    }
    std::cout<<"AUDIT video frames="<<rgb.size()/bytes<<" before="<<before
        <<" after="<<after<<" blue="<<maxBlue<<" ink="<<ink<<std::endl;
    check(before>2&&after>2&&ink>8,"recording follows placement and first handwriting");
    check(maxBlue==0,"blue editing border and grip absent from every decoded frame");
}

#include "lesson_checks.h"
#include "live_stroke_checks.h"

static void runAudit()
{
    output = qEnvironmentVariable("OPENBOARD_AUDIT_DIR");
    check(!output.isEmpty(), "audit directory set");
    auto *board = UBApplication::boardController;
    auto *main = UBApplication::mainWindow;
    QFontDatabase::addApplicationFont("C:/Windows/Fonts/msyhbd.ttc");
    UBApplication::applicationController->showBoard();
    board->paletteManager()->tipsPalette()->hide();
    main->setAnimated(false);
    main->resize(1366,768);
    board->addScene();
    board->setBorderlessPageSize(true);
    auto scene = board->activeScene();
    auto *view = board->controlView();
    auto *tools = UBDrawingController::drawingController();
    tools->setStylusTool(UBStylusTool::Pen);
    settle();
    view->setSceneRect(-12000, -12000, 24000, 24000);
    view->resetTransform();
    view->centerOn(2360,-1540);
    settle();
    QSize size = view->viewport()->size();
    const auto scenario = qEnvironmentVariable("OPENBOARD_AUDIT_CASE");
    if (scenario=="movingink" || scenario=="inkdelay") {
        movingInkChecks(board);
        return;
    }
    if (scenario=="liveink" || scenario=="inkstress") {
        liveInkChecks(board);
        return;
    }
    if (scenario=="interrupt" || scenario=="midundo" || scenario=="busy"
            || scenario=="firstundo" || scenario=="pagecontact" || scenario=="lostup") {
        auto *port = view->viewport();
        main->activateWindow();
        view->setFocus();
        settle();
        auto *stack = UBApplication::undoStack.data();
        const auto start = stack->index();
        if (scenario!="firstundo") {
            draw(view,{210,175},{400,195},true);
            check(stack->index()==start+1, "first independent pen stroke");
        }
        const QPointingDevice pen("lesson pen",947,QInputDevice::DeviceType::Stylus,
              QPointingDevice::PointerType::Pen,QInputDevice::Capability::Position|QInputDevice::Capability::Pressure,1,1);
        auto send = [&](QEvent::Type kind, QPointF pt) {
            const auto button = kind==QEvent::TabletMove ? Qt::NoButton : Qt::LeftButton;
            const bool released = kind==QEvent::TabletRelease;
            QTabletEvent ev(kind,&pen,pt,port->mapToGlobal(pt),released?0.:.82,0,0,0,0,0,
                            Qt::NoModifier,button,released ? Qt::NoButton : Qt::LeftButton);
            QApplication::sendEvent(port,&ev);
        };
        send(QEvent::TabletPress,{210,270});
        send(QEvent::TabletMove,{330,295});
        if (scenario=="firstundo") {
            keyToView(view,Qt::Key_Z,Qt::ControlModifier);
            send(QEvent::TabletRelease,{330,295});
            settle();
            check(stack->index()==start && stack->canRedo(),"first stroke can be undone before pen up");
            board->redo();
            check(stack->index()==start+1,"first stroke can be redone independently");
        } else if (scenario=="pagecontact") {
            const auto index=board->activeSceneIndex();
            board->addScene();
            send(QEvent::TabletRelease,{330,295});
            settle();
            check(!UBApplication::undoStack->canUndo(),"new page ignores a late pen up");
            board->setActiveDocumentScene(index);
            settle();
            check(stack==UBApplication::undoStack && stack->index()==start+2,"previous page keeps interrupted stroke");
        } else if (scenario=="lostup") {
            draw(view,{710,365},{975,430},true);
            check(stack->index()==start+3,"separate pen down recovers from missing pen up");
        } else if (scenario=="interrupt") {
            QEvent inactive(QEvent::WindowDeactivate);
            QApplication::sendEvent(view,&inactive);
            settle();
            const bool saved = stack->index()==start+2;
            draw(view,{680,330},{970,360},true);
            snapshot("31-interrupted-pen");
            qInfo()<<"INTERRUPTED committed before next press"<<saved<<"steps after third"<<stack->index()-start;
            check(saved && stack->index()==start+3, "focus loss commits a live stroke; no ink bridge to the following stroke");
            keyToView(view,Qt::Key_Z,Qt::ControlModifier);
            check(stack->index()==start+2,"undo removes only the following stroke");
        } else if (scenario=="midundo") {
            keyToView(view,Qt::Key_Z,Qt::ControlModifier);
            const auto during = stack->index()-start;
            send(QEvent::TabletRelease,{330,295});
            settle();
            snapshot("32-midundo");
            qInfo()<<"MIDUNDO during / up / redo"<<during<<stack->index()-start<<stack->canRedo();
            check(during==1 && stack->index()==start+1 && stack->canRedo(),
                  "undo during pen contact never erases previous committed work");
            board->redo();
            check(stack->index()==start+2,"redo restores interrupted stroke");
        } else {
            class Probe final : public QGraphicsRectItem {
            public:
                int renders=0;
                UBGraphicsScene *canvas=nullptr;
                void paint(QPainter *,const QStyleOptionGraphicsItem *,QWidget *) override {
                    if (canvas->renderingContext()==UBGraphicsScene::Overview) ++renders;
                }
            };
            auto *probe = new Probe;
            probe->canvas = scene.get();
            probe->setRect(QRectF(view->mapToScene(QPoint(270,182)),QSizeF(12,12)));
            scene->addItem(probe);
            for (int i=0;i<40;++i) {
                send(QEvent::TabletMove,{330.+i*12,295.+(i%7)*4});
                QEventLoop tick;
                QTimer::singleShot(19,&tick,&QEventLoop::quit);
                tick.exec();
            }
            const int active = probe->renders;
            send(QEvent::TabletRelease,{798,311});
            QEventLoop finish;
            QTimer::singleShot(440,&finish,&QEventLoop::quit);
            finish.exec();
            const int completed = probe->renders-active;
            qInfo()<<"OVERVIEW renders during contact / after release"<<active<<completed;
            scene->removeItem(probe);
            check(!active && completed==1,"overview batches pen work until release");
        }
        return;
    }
    if (scenario=="obstacles") {
        auto *port = view->viewport();
        auto *map = main->findChild<QWidget*>("ubBoardOverview");
        check(map && map->isVisible(), "map visible at paste time");
        auto obstacle = [&]{ return QRectF(port->mapFromGlobal(map->mapToGlobal(QPoint())), map->size()); };
        main->activateWindow();
        view->setFocus();
        settle();
        auto *stack = UBApplication::undoStack.data();
        const int index = stack->index();
        int overlap = 0;
        for (int n=0; n<3; ++n) {
            const auto point = n==2 ? QPointF(port->rect().center()) :
                n==0 ? obstacle().topLeft() - QPointF(32,32) : obstacle().center()-QPointF(0,obstacle().height()*.6);
            check(!obstacle().contains(point), "pointer is on canvas, not on a control");
            movePointer(port,point);
            QApplication::clipboard()->setImage(n==0 ? lesson() : lesson().scaledToWidth(200));
            keyToView(view,Qt::Key_V,Qt::ControlModifier);
            check(preview(view) && pictures(scene).size()==1, "positioning active");
            auto rect = view->viewportTransform().mapRect(pictures(scene).front()->sceneBoundingRect());
            const auto controls = rect.adjusted(-12,-34,12,12);
            qInfo()<<"PASTE position"<<point<<"picture"<<rect<<"obstacle"<<obstacle()<<"covered"<<controls.intersected(obstacle());
            overlap += controls.intersects(obstacle());
            if (n==0) snapshot("30-corner");
            if (n==2) check(QLineF(point,rect.center()).length()<2, "unobstructed anchor stays exact");
            keyToView(view,Qt::Key_Escape);
            check(pictures(scene).isEmpty() && stack->index()==index, "escape cancels only that image");
        }
        check(!overlap,"pasted image and all handles clear the overview");
        return;
    }
    if (scenario=="close") {
        lessonChecks(board,"stress");
        return;
    }
    if (scenario == "keys" || scenario == "zoom" || scenario == "lesson" || scenario == "history" ||
            scenario == "actions" || scenario == "stress" || scenario == "sources") {
        lessonChecks(board,scenario);
        return;
    }
    if (qEnvironmentVariable("OPENBOARD_AUDIT_CASE")=="video") { mp4Test(board); return; }
    if (qEnvironmentVariable("OPENBOARD_AUDIT_CASE")=="broad") { broaderAudit(board); return; }
    if (qEnvironmentVariable("OPENBOARD_AUDIT_CASE")=="quick") { quickTest(board); return; }
    QPointF position(size.width()-32,54);
    movePointer(view->viewport(), position);
    auto frame = lesson();
    auto *item = pasteImage(board,frame);
    settle();
    auto report = [&](const char *name, QGraphicsItem *picture) {
        QRectF r = view->viewportTransform().mapRect(picture->sceneBoundingRect());
        std::cout << "AUDIT " << name << ": " << r.x() << "," << r.y() << " " << r.width() << "x" << r.height()
                  << " on " << size.width() << "x" << size.height()
                  << " pen=" << (tools->stylusTool()==UBStylusTool::Pen) << std::endl;
    };
    report("pixels", item);
    snapshot("01-clipboard");
    board->undo(); settle();
    const auto path = output + "/lesson.png";
    check(frame.save(path), "saved synthetic exercise");
    auto *mime = new QMimeData;
    mime->setUrls({QUrl::fromLocalFile(path)});
    QApplication::clipboard()->setMimeData(mime);
    movePointer(view->viewport(),position);
    board->paste(); settle();
    check(pictures(scene).size()==1,"file paste creates one picture");
    report("file",pictures(scene).front());
    snapshot("02-file");
    main->resize(1024,690);
    auto *rec = UBPodcastController::instance();
    rec->toggleRecordingPalette(true);
    snapshot("03-compact");
    rec->toggleRecordingPalette(false);
    main->resize(1560,900);
    UBApplication::applicationController->showDocument();
    snapshot("04-history");
    std::cout << "PASS " << checks << " baseline client checks" << std::endl;
}
static QString closingDocument;
static bool closingRequested = false;
static void whenReady()
{
    if (!QThread::currentThread()->loopLevel() || !UBApplication::boardController || !UBApplication::boardController->activeScene()) {
        QTimer::singleShot(100,qApp,whenReady); return;
    }
    try {
        runAudit();
        if (qEnvironmentVariable("OPENBOARD_AUDIT_CASE")=="close") {
            closingDocument=UBApplication::boardController->selectedDocument()->persistencePath();
            closingRequested=true;
            UBApplication::mainWindow->actionQuit->trigger();
            return;
        }
        std::_Exit(0);
    }
    catch(const std::exception &error) { std::cerr << error.what() << std::endl; std::_Exit(1); }
}
int main(int argc, char **argv)
{
    if (qEnvironmentVariable("QT_QPA_PLATFORM") != "offscreen") return 2;
    // The stock 800px offscreen display clips real window-routed input
    // on a panned, 150% board. Use a display large enough for its window.
    if (!QFile::exists("tests/input/offscreen-board.json")) return 2;
    qputenv("QT_QPA_PLATFORM", "offscreen:configfile=tests/input/offscreen-board.json");
    Q_INIT_RESOURCE(OpenBoard);
    UBApplication app("OpenBoard-audit-tests",argc,argv);
    qInfo() << "AUDIT screen" << QGuiApplication::primaryScreen()->geometry();
    QFontDatabase::addApplicationFont("C:/Windows/Fonts/msyh.ttc");
    QFontDatabase::addApplicationFont("C:/Windows/Fonts/segoeui.ttf");
    QApplication::setFont(QFont("Microsoft YaHei",9));
    const auto profile=qEnvironmentVariable("OPENBOARD_PASTE_TEST_PROFILE");
    if (profile.isEmpty() || QDir::cleanPath(UBSettings::userDataDirectory())!=QDir::cleanPath(profile)) return 2;
    UBSettings::settings()->appStartupHintsEnabled->setBool(false);
    UBSettings::settings()->appStartupBehavior->set(UBSettings::ShowDocumentHistory);
    QTimer::singleShot(300,qApp,whenReady);
    QTimer::singleShot(60000,qApp,[]{std::_Exit(4);});
    const int result=app.exec("");
    const bool saved=closingRequested && result==0 && !closingDocument.isEmpty()
            && QDir(closingDocument).entryList({"page*.svg"},QDir::Files).size()>=12;
    app.cleanup();
    std::cout<<(saved?"PASS ":"FAIL ")<<"quit and cleanup with multi-page histories and saved SVG pages"<<std::endl;
    return saved?0:1;
}
