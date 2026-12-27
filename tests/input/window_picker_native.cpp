// Full client and a separate, synthetic borderless Win32 target. No desktop,
// microphone, camera or user application is recorded or captured.
#define main oldPasteMain
#define runTests oldPasteTests
#define runWhenReady oldPasteReady
#include "paste_position_native.cpp"
#undef main
#undef runTests
#undef runWhenReady
#include "podcast/UBPodcastController.h"
#include "podcast/UBPodcastRecordingPalette.h"
#include "desktop/UBCustomCaptureWindow.h"
#include "desktop/UBDesktopAnnotationController.h"
#include <QProcess>
#include <windows.h>

static LRESULT CALLBACK targetProc(HWND window, UINT msg, WPARAM w, LPARAM l)
{
    if(msg==WM_PRINT||msg==WM_PRINTCLIENT||msg==WM_ERASEBKGND||msg==WM_PAINT){
        RECT rect={};GetClientRect(window,&rect);
        PAINTSTRUCT ps={};
        const auto dc=msg==WM_PAINT?BeginPaint(window,&ps):reinterpret_cast<HDC>(w);
        const auto mode=GetWindowLongPtrW(window,GWLP_USERDATA);
        if(mode==2&&(msg==WM_PRINT||msg==WM_PRINTCLIENT)){
            rect.right=rect.right*2/3;rect.bottom=rect.bottom*2/3;
        }
        const auto brush=CreateSolidBrush(mode==1||mode==3?RGB(0,0,0):RGB(38,92,164));
        FillRect(dc,&rect,brush);DeleteObject(brush);
        if(mode==3){
            rect.right=rect.right*2/3;rect.bottom=rect.bottom*2/3;
            const auto foreground=CreateSolidBrush(RGB(38,92,164));
            FillRect(dc,&rect,foreground);DeleteObject(foreground);
        }
        if(msg==WM_PAINT)EndPaint(window,&ps);
        return 1;
    }
    if(msg==WM_DESTROY){PostQuitMessage(0);return 0;}
    return DefWindowProcW(window,msg,w,l);
}
static int targetMain(int mode)
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const auto instance=GetModuleHandleW(nullptr);
    WNDCLASSW cls={};cls.hInstance=instance;cls.lpfnWndProc=targetProc;cls.lpszClassName=L"OpenBoardWindowPickerFixture";
    RegisterClassW(&cls);
    HWND target=CreateWindowExW(WS_EX_APPWINDOW|WS_EX_TOPMOST,cls.lpszClassName,L"",WS_POPUP,
            360,360,560,300,nullptr,nullptr,instance,nullptr);
    if(!target)return 2;
    SetWindowLongPtrW(target,GWLP_USERDATA,mode);
    if(!mode)CreateWindowW(L"STATIC",L"Synthetic class content",WS_VISIBLE|WS_CHILD,40,55,200,40,target,nullptr,instance,nullptr);
    ShowWindow(target,SW_SHOWNORMAL);
    std::cout<<reinterpret_cast<quintptr>(target)<<std::endl;
    MSG msg={};while(GetMessageW(&msg,nullptr,0,0)>0){TranslateMessage(&msg);DispatchMessageW(&msg);}
    return 0;
}
static QWidget *top(const QString &name)
{
    for(auto *widget:QApplication::topLevelWidgets())if(widget->isVisible()&&widget->objectName()==name)return widget;
    return nullptr;
}
static QPushButton *button(QWidget *parent,const QString &text)
{
    for(auto *item:parent->findChildren<QPushButton*>())if(item->text()==text)return item;
    return nullptr;
}
static POINT buttonNativeCenter(QWidget *picker,QPushButton *control)
{
    const HWND hwnd=reinterpret_cast<HWND>(picker->winId());
    POINT origin={};
    RECT client={};
    GetClientRect(hwnd,&client);
    ClientToScreen(hwnd,&origin);
    const QPoint local=control->mapTo(picker,control->rect().center());
    return {origin.x+qRound(local.x()*qreal(client.right)/picker->width()),
            origin.y+qRound(local.y()*qreal(client.bottom)/picker->height())};
}
static bool clickPickerButton(QWidget *picker,QPushButton *control)
{
    if(!control)return false;
    const POINT hit=buttonNativeCenter(picker,control);
    if(GetAncestor(WindowFromPoint(hit),GA_ROOT)!=reinterpret_cast<HWND>(picker->winId()))
        return false;
    // Only deliver the test click when the actual Windows hit is this dialog.
    // Calling QPushButton::click() directly would miss an overlying HWND.
    const QPoint p=control->rect().center();
    QMouseEvent press(QEvent::MouseButtonPress,p,control->mapToGlobal(p),
            Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease,p,control->mapToGlobal(p),
            Qt::LeftButton,Qt::NoButton,Qt::NoModifier);
    QApplication::sendEvent(control,&press);QApplication::sendEvent(control,&release);
    return true;
}
static bool choose(HWND target)
{
    RECT rect={};GetWindowRect(target,&rect);
    const QPoint physical(rect.left+90,rect.top+70); // within the child control
    for(auto *widget:QApplication::topLevelWidgets()){
        if(!widget->isVisible()||widget->objectName()!="windowPickOverlay")continue;
        RECT bounds={};GetWindowRect(reinterpret_cast<HWND>(widget->winId()),&bounds);
        if(physical.x()<bounds.left||physical.x()>=bounds.right||physical.y()<bounds.top||physical.y()>=bounds.bottom)continue;
        const QPoint p(qRound((physical.x()-bounds.left)*qreal(widget->width())/(bounds.right-bounds.left)),
                qRound((physical.y()-bounds.top)*qreal(widget->height())/(bounds.bottom-bounds.top)));
        QMouseEvent press(QEvent::MouseButtonPress,p,widget->mapToGlobal(p),Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
        QMouseEvent release(QEvent::MouseButtonRelease,p,widget->mapToGlobal(p),Qt::LeftButton,Qt::NoButton,Qt::NoModifier);
        const POINT hit={physical.x(),physical.y()};
        const bool intercepts=GetAncestor(WindowFromPoint(hit),GA_ROOT)==reinterpret_cast<HWND>(widget->winId());
        QApplication::sendEvent(widget,&press);QApplication::sendEvent(widget,&release);return intercepts;
    }
    return false;
}
static bool tablet(QWidget *widget,QEvent::Type type,const QPoint &p)
{
    static const QPointingDevice pen(QStringLiteral("Synthetic pen"),73,
            QInputDevice::DeviceType::Stylus,QPointingDevice::PointerType::Pen,
            QInputDevice::Capability::Position|QInputDevice::Capability::Pressure,1,1);
    QTabletEvent event(type,&pen,p,widget->mapToGlobal(p),
            type==QEvent::TabletRelease?0:.65,0,0,0,0,0,Qt::NoModifier,
            type==QEvent::TabletMove?Qt::NoButton:Qt::LeftButton,
            type==QEvent::TabletRelease?Qt::NoButton:Qt::LeftButton);
    QApplication::sendEvent(widget,&event);
    return event.isAccepted();
}

static void areaPenTest(UBPodcastController *recorder)
{
    auto *application=UBApplication::applicationController;
    application->showDesktop(true);
    recorder->setDesktopCaptureMode(UBPodcastController::AreaCapture);
    QPoint regionPoint;
    bool selectedWithPen=false;
    QTimer driver;
    QObject::connect(&driver,&QTimer::timeout,qApp,[&] {
        UBCustomCaptureWindow *picker=nullptr;
        for(auto *widget:QApplication::topLevelWidgets())
            if(widget->isVisible()&&(picker=qobject_cast<UBCustomCaptureWindow*>(widget)))break;
        if(!picker)return;
        driver.stop();
        const QPoint origin(picker->width()/3,picker->height()/3);
        regionPoint=picker->mapToGlobal(origin+QPoint(30,30));
        const bool down=tablet(picker,QEvent::TabletPress,origin);
        const bool move=tablet(picker,QEvent::TabletMove,origin+QPoint(150,90));
        const bool up=tablet(picker,QEvent::TabletRelease,origin+QPoint(170,100));
        std::cout<<"Area drag accepted events "<<down<<move<<up
                <<"; result "<<picker->result()<<"; size "<<picker->selectedRect().width()
                <<"x"<<picker->selectedRect().height()<<std::endl;
        selectedWithPen=picker->result()==QDialog::Accepted
                && picker->selectedRect().size()==QSize(171,101);
        if(!selectedWithPen)picker->reject();
    });
    driver.start(60);
    QTimer watchdog;
    watchdog.setSingleShot(true);
    QObject::connect(&watchdog,&QTimer::timeout,qApp,[] {
        if(auto *dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget())){
            std::cout<<"Area watchdog closed "<<dialog->metaObject()->className()<<std::endl;
            dialog->reject();
        }
    });
    watchdog.start(4000);
    const bool prepared=recorder->prepareDesktopCapture();
    watchdog.stop();
    std::cout<<"Area prepared "<<prepared<<"; selection driven "<<!driver.isActive()<<std::endl;
    driver.stop();
    check(prepared&&selectedWithPen,"a real desktop-mode area selection accepts pen down/move/up without mouse synthesis");
    QApplication::processEvents();
    auto *view=application->uninotesController()->drawingView();
    check(top("recordingAreaIndicator")!=nullptr,"area indicator remains visible after pen release");
    UBDrawingController::drawingController()->setStylusTool(UBStylusTool::Pen);
    QApplication::processEvents();
    view->viewport()->repaint();
    const auto hwnd=reinterpret_cast<HWND>(view->winId());
    RECT bounds={};GetWindowRect(hwnd,&bounds);
    const QPoint viewPoint=view->mapFromGlobal(regionPoint);
    const POINT physical={bounds.left+qRound(viewPoint.x()*qreal(bounds.right-bounds.left)/view->width()),
                          bounds.top+qRound(viewPoint.y()*qreal(bounds.bottom-bounds.top)/view->height())};
    check(GetAncestor(WindowFromPoint(physical),GA_ROOT)==hwnd,"native hit inside selection reaches the ink window, not the range indicator");
    const QPoint local=view->viewport()->mapFromGlobal(regionPoint);
    for(bool pressure:{true,false}){
        UBSettings::settings()->boardPenPressureSensitive->setBool(pressure);
        const auto before=view->scene()->items().size();
        tablet(view->viewport(),QEvent::TabletPress,local);
        tablet(view->viewport(),QEvent::TabletMove,local+QPoint(25,8));
        tablet(view->viewport(),QEvent::TabletRelease,local+QPoint(29,10));
        check(view->scene()->items().size()>before,
                pressure?"desktop pen draws after selection":"fixed-width desktop pen draws without synthesized mouse events");
    }

    auto *passthrough=recorder->desktopPenPassthroughAction();
    auto *returnAction=recorder->returnToBoardAction();
    UBPodcastRecordingPalette *controls=nullptr;
    for(auto *widget:QApplication::topLevelWidgets())
        if(widget->isVisible()&&(controls=qobject_cast<UBPodcastRecordingPalette*>(widget)))break;
    auto *menu=controls?controls->findChild<QMenu*>("recordingSettingsMenu"):nullptr;
    auto *passthroughButton=controls?controls->findChild<QToolButton*>("actionDesktopPenPassthroughButton"):nullptr;
    auto *returnButton=controls?controls->findChild<QToolButton*>("actionRecordingReturnToBoardButton"):nullptr;
    check(menu&&passthroughButton&&returnButton
            &&passthroughButton->defaultAction()==passthrough&&returnButton->defaultAction()==returnAction
            &&!menu->actions().contains(passthrough)&&!menu->actions().contains(returnAction),
            "the two desktop controls are on the recording strip, not the settings menu");
    check(passthroughButton->isVisible()&&returnButton->isVisible()&&!passthroughButton->isChecked()
            &&passthroughButton->text()==QStringLiteral("仅录制：关")
            &&controls->rect().contains(passthroughButton->geometry())
            &&controls->rect().contains(returnButton->geometry()),
            "desktop strip shows complete text and both controls fit without clipping");
    const QString screenshotPath=qEnvironmentVariable("OPENBOARD_RECORD_STRIP_TEST_OUTPUT");
    if(!screenshotPath.isEmpty())controls->grab().save(screenshotPath+"/desktop-controls-off.png");
    const auto controlsHwnd=reinterpret_cast<HWND>(controls->winId());
    QProcess target;
    target.start(QCoreApplication::applicationFilePath(),{"--0-fixture"});
    check(target.waitForStarted(5000)&&target.waitForReadyRead(5000),"independent live-app fixture started");
    const HWND appWindow=reinterpret_cast<HWND>(static_cast<quintptr>(target.readLine().trimmed().toULongLong()));
    SetWindowPos(appWindow,HWND_NOTOPMOST,physical.x-140,physical.y-100,360,230,SWP_NOACTIVATE);
    const auto beforeModeSwitch=view->scene()->items().size();
    passthroughButton->click();
    QApplication::processEvents();
    check(passthrough->isChecked()&&!view->isVisible()&&!IsWindowVisible(hwnd),
            "record-only mode removes the annotation window, including existing ink, from native hit testing");
    check(controls->isVisible()&&IsWindowVisible(controlsHwnd)&&!GetWindow(controlsHwnd,GW_OWNER),
            "recording controls stay available, detached from the hidden native owner");
    check(top("recordingAreaIndicator")!=nullptr,"the selected range survives switching to record-only mode");
    check(GetAncestor(WindowFromPoint(physical),GA_ROOT)==appWindow,
            "Windows now targets the separate live-app window inside the recording area");
    check(passthroughButton->isChecked()&&passthroughButton->text()==QStringLiteral("仅录制：开")
            &&returnButton->isEnabled()&&returnButton->isVisible(),
            "active passthrough shows its state and keeps the direct route back");
    if(!screenshotPath.isEmpty())controls->grab().save(screenshotPath+"/desktop-controls-on.png");
    for(auto state:{UBPodcastController::Recording,UBPodcastController::Paused,UBPodcastController::Stopping}){
        // Drive the strip's presentation using the same state slot as the real
        // encoder. This fixture does not capture desktop pixels or start audio.
        controls->recordingStateChanged(state);
        check(passthroughButton->isVisible()&&returnButton->isVisible()
                &&!passthroughButton->isEnabled()&&!returnButton->isEnabled()
                &&passthroughButton->isChecked(),
                "desktop controls stay visible, selected state intact, but locked until idle");
        passthroughButton->click();
        returnButton->click();
        check(passthrough->isChecked()&&application->isShowingDesktop(),
                "clicking a locked control cannot change the desktop mode");
    }
    if(!screenshotPath.isEmpty())controls->grab().save(screenshotPath+"/desktop-controls-stopping.png");
    controls->recordingStateChanged(UBPodcastController::Stopped);
    passthroughButton->click();
    QApplication::processEvents();
    check(!passthrough->isChecked()&&view->isVisible()&&IsWindowVisible(hwnd)
            &&GetWindow(controlsHwnd,GW_OWNER)==hwnd,
            "turning passthrough off restores the normal annotation window and controls");
    check(view->scene()->items().size()==beforeModeSwitch,"switching modes preserves existing OpenBoard annotations");
    passthroughButton->click();
    const auto boardScene=UBApplication::boardController->activeScene();
    returnButton->click();
    check(!application->isShowingDesktop()&&UBApplication::boardController->activeScene()==boardScene,
            "the recording strip returns to the existing whiteboard page even when the annotation toolbar is hidden");
    check(!passthrough->isVisible()&&!passthrough->isChecked()
            &&!returnAction->isVisible()&&!top("recordingAreaIndicator"),
            "returning to the board clears the desktop-only mode and range indicator");
    PostMessageW(appWindow,WM_CLOSE,0,0);
    if(!target.waitForFinished(3000)){target.kill();target.waitForFinished();}
}

static void tests()
{
    UBApplication::boardController->paletteManager()->tipsPalette()->hide();
    auto *recorder=UBPodcastController::instance();
    auto run=[&](int mode,bool cancel,bool list=false,bool mouseCancel=false){
        const bool black=mode==1;
        QProcess process;process.start(QCoreApplication::applicationFilePath(),{QString("--%1-fixture").arg(mode)});
        check(process.waitForStarted(5000)&&process.waitForReadyRead(5000),"separate Win32 target started");
        bool parsed=false;const auto handle=process.readLine().trimmed().toULongLong(&parsed);
        const HWND hwnd=reinterpret_cast<HWND>(static_cast<quintptr>(handle));
        check(parsed&&IsWindow(hwnd)&&!(GetWindowLongPtrW(hwnd,GWL_STYLE)&WS_CAPTION),"target has neither caption nor title");
        recorder->setDesktopCaptureMode(UBPodcastController::ApplicationWindowCapture);
        QTimer driver;driver.setInterval(80);
        bool routed=false,sawPreview=false,confirmEnabled=false,deadline=false,intercepts=false;
        bool controlsHit=false, moved=false, initialHit=false, oldHitIsOverlay=false;
        POINT previousCenter={};
        QImage previewImage;
        QElapsedTimer elapsed;elapsed.start();
        QObject::connect(&driver,&QTimer::timeout,qApp,[&]{
            if(elapsed.elapsed()>8500){deadline=true;if(auto *dialog=QApplication::activeModalWidget())dialog->close();return;}
            if(auto *picker=top("windowPickDialog")){
                if(cancel&&!mouseCancel){QKeyEvent esc(QEvent::KeyPress,Qt::Key_Escape,Qt::NoModifier);QApplication::sendEvent(picker,&esc);return;}
                if(!routed){
                    if(list&&!moved){
                        auto *listButton=button(picker,QStringLiteral("从列表选择"));
                        if(!listButton)return;
                        previousCenter=buttonNativeCenter(picker,listButton);
                        initialHit=GetAncestor(WindowFromPoint(previousCenter),GA_ROOT)
                                ==reinterpret_cast<HWND>(picker->winId());
                        picker->move(picker->pos()+QPoint(0,175));
                        moved=true;
                        return;
                    }
                    routed=true;
                    if(list){
                        const HWND oldHit=GetAncestor(WindowFromPoint(previousCenter),GA_ROOT);
                        for(auto *widget:QApplication::topLevelWidgets())
                            if(widget->isVisible()&&widget->objectName()=="windowPickOverlay"
                                    &&reinterpret_cast<HWND>(widget->winId())==oldHit)oldHitIsOverlay=true;
                        controlsHit=clickPickerButton(picker,button(picker,QStringLiteral("从列表选择")));
                    }else if(mouseCancel)controlsHit=clickPickerButton(picker,button(picker,QStringLiteral("取消")));
                    else intercepts=choose(hwnd);
                    if((list||mouseCancel)&&!controlsHit)picker->close();
                }
            }
            if(list){
                if(auto *input=qobject_cast<QInputDialog*>(QApplication::activeModalWidget())){
                    for(const auto &item:input->comboBoxItems())if(item.contains("OpenBoard-window-picker-tests",Qt::CaseInsensitive)){
                        input->setTextValue(item);input->accept();break;
                    }
                }
            }
            if(auto *preview=top("windowCapturePreview")){
                sawPreview=true;
                auto *confirm=button(preview,QStringLiteral("使用此窗口"));
                if(confirm&&confirm->isEnabled()){
                    confirmEnabled=true;
                    for(auto *label:preview->findChildren<QLabel*>())
                        if(!label->pixmap().isNull()) previewImage=label->pixmap().toImage();
                    const auto path=qEnvironmentVariable("OPENBOARD_FILL_TEST_OUTPUT");
                    if(!black&&!path.isEmpty())preview->grab().save(path+QString("/window-preview-%1.png").arg(mode));
                    confirm->click();
                }else if(black){
                    for(auto *label:preview->findChildren<QLabel*>())if(label->text().contains(QStringLiteral("选区录制"))){
                        const auto path=qEnvironmentVariable("OPENBOARD_FILL_TEST_OUTPUT");
                        if(!path.isEmpty())preview->grab().save(path+"/window-unavailable.png");
                        if(auto *reject=button(preview,QStringLiteral("取消")))reject->click();break;
                    }
                }
            }
        });driver.start();
        const bool selected=recorder->prepareDesktopCapture();driver.stop();
        PostMessageW(hwnd,WM_CLOSE,0,0);if(!process.waitForFinished(3000)){process.kill();process.waitForFinished();}
        check(!deadline,"picker or preview finished without watchdog");
        check(!top("windowPickOverlay"),"no input overlay remains after selection or cancellation");
        if(list){
            check(initialHit,"Windows mouse hit on list is not intercepted by the full-screen overlay");
            check(controlsHit&&oldHitIsOverlay,"moving the dialog updates its click-through cutout");
        }
        if(mouseCancel)check(controlsHit,"Windows mouse hit on Cancel reaches the dialog");
        if(!cancel&&!list)check(intercepts,"desktop hit-testing puts the input overlay above the target, not the target itself");
        if(cancel)check(!selected&&!sawPreview,"cancellation does not capture a frame");
        else if(black)check(!selected&&sawPreview&&!confirmEnabled,"blank frame cannot be confirmed and never falls back to screen capture");
        else check(selected&&routed&&sawPreview&&confirmEnabled,list?"fallback list includes titleless window by process name and confirms preview":"clicking within child content previews and confirms the titleless top-level window");
        if(mode==2||mode==3){
            check(!previewImage.isNull(),"window preview contains captured pixels");
            const QColor nearBottomRight=previewImage.pixelColor(previewImage.width()*9/10,previewImage.height()*9/10);
            check(nearBottomRight==(mode==2?QColor(38,92,164):QColor(Qt::black)),
                    mode==2?"unwritten DPI padding is removed and content fills the window":"painted black margins are preserved");
        }
    };
    run(0,false);run(1,false);run(0,true);run(0,false,true);run(0,true,false,true);run(2,false);run(3,false);
    areaPenTest(recorder);
    std::cout<<"PASS "<<checks<<" Windows window picker checks"<<std::endl;
}
static void ready(){
    if(QThread::currentThread()->loopLevel()==0||!UBApplication::boardController||!UBApplication::boardController->activeScene()){QTimer::singleShot(100,qApp,ready);return;}
    try{tests();QCoreApplication::exit(0);}catch(const std::exception& e){std::cerr<<e.what()<<std::endl;QCoreApplication::exit(1);}
}
int main(int argc,char** argv){
    if(argc>1&&QString::fromLatin1(argv[1]).endsWith("-fixture"))return targetMain(QString::fromLatin1(argv[1]).mid(2,1).toInt());
    if(qEnvironmentVariable("QT_QPA_PLATFORM")!="windows")return 2;
    Q_INIT_RESOURCE(OpenBoard);UBApplication app("OpenBoard-window-picker-test",argc,argv);
    const auto expectedVersion=qEnvironmentVariable("OPENBOARD_EXPECTED_TEST_VERSION");
    if(!expectedVersion.isEmpty()&&QCoreApplication::applicationVersion()!=expectedVersion)return 2;
    const auto profile=qEnvironmentVariable("OPENBOARD_PASTE_TEST_PROFILE");
    if(profile.isEmpty()||QDir::cleanPath(UBSettings::userDataDirectory())!=QDir::cleanPath(profile))return 2;
    UBSettings::settings()->appStartupHintsEnabled->setBool(false);
    UBSettings::settings()->setValue("App/LastStartupHintsVersion",QCoreApplication::applicationVersion());
    UBSettings::settings()->appStartupBehavior->set(UBSettings::ShowDocumentHistory);
    QTimer::singleShot(500,qApp,ready);QTimer::singleShot(55000,qApp,[]{std::_Exit(4);});
    const int result=app.exec("");app.cleanup();return result;
}
