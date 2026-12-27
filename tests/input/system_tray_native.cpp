// Isolated profile: no user clipboard, documents, microphone or media capture.
#define main oldPasteMain
#define runTests oldPasteTests
#define runWhenReady oldPasteReady
#include "paste_position_native.cpp"
#undef main
#undef runTests
#undef runWhenReady
#include <QSystemTrayIcon>
#include "podcast/UBPodcastController.h"
static bool lifecycleCompleted=false,lifecycleTimedOut=false;
static void tests()
{
    auto* main=UBApplication::mainWindow;auto* app=UBApplication::app();
    UBApplication::boardController->paletteManager()->tipsPalette()->hide();
    auto* tray=app->findChild<QSystemTrayIcon*>("ubSystemTray");
    check(tray&&tray->isVisible()&&!tray->icon().isNull(),"persistent tray icon uses the existing application icon");
    auto* menu=tray->contextMenu();check(menu&&menu->actions().size()==3,"tray menu has open, separator and exit only");
    auto* open=menu->findChild<QAction*>("ubTrayOpen");auto* exit=menu->findChild<QAction*>("ubTrayExit");
    check(open&&exit&&open->isEnabled()&&exit->isEnabled(),"tray commands are enabled when idle");
    auto* board=UBApplication::boardController;auto document=board->selectedDocument();const int page=board->activeSceneIndex();
    UBApplication::applicationController->showDocument();main->showMaximized();settle();main->hide();
    tray->activated(QSystemTrayIcon::Trigger);check(!main->isVisible(),"single click does not unexpectedly open the window");
    tray->activated(QSystemTrayIcon::DoubleClick);settle();
    check(main->isVisible()&&main->isMaximized(),"double click restores the hidden window and maximized state");
    check(main->documentToolBar->isVisible()&&document==board->selectedDocument()&&page==board->activeSceneIndex(),"restore preserves history mode, document and current page");
    main->showMinimized();settle();open->trigger();settle();
    check(main->isVisible()&&!main->isMinimized(),"tray open restores a minimized application");
    QDialog dialog(main);dialog.setModal(true);dialog.show();settle();
    tray->activated(QSystemTrayIcon::DoubleClick);exit->trigger();
    check(dialog.isVisible()&&!UBApplication::isClosing,"tray commands do not bypass a modal save dialog");
    dialog.hide();settle();
    auto* recorder=UBPodcastController::instance();
    for(auto state:{UBPodcastController::Recording,UBPodcastController::Paused,UBPodcastController::Stopping}){
        recorder->recordingStateChanged(state);
        check(!exit->isEnabled(),"exit is disabled while recording, paused or saving");
    }
    recorder->recordingStateChanged(UBPodcastController::Stopped);
    check(exit->isEnabled(),"exit re-enables after the recording has finished");
    const auto output=qEnvironmentVariable("OPENBOARD_FILL_TEST_OUTPUT");
    if(!output.isEmpty()){
        menu->popup(main->mapToGlobal(QPoint(150,150)));settle();
        check(menu->grab().save(output+"/tray-menu.png"),"actual tray command menu captured");menu->hide();
    }
    exit->trigger();check(UBApplication::isClosing&&!tray->isVisible(),"explicit exit uses normal save/exit and removes the icon");
    std::cout<<"PASS "<<checks<<" system tray lifecycle checks"<<std::endl;
}
static void ready(){
    if(QThread::currentThread()->loopLevel()==0||!UBApplication::boardController||!UBApplication::boardController->activeScene()){QTimer::singleShot(100,qApp,ready);return;}
    try{
        tests();lifecycleCompleted=true;
        // A quit veto leaves exec() running. Treat that as failure rather
        // than masking it with a successful forced process termination.
        QTimer::singleShot(3000,qApp,[]{lifecycleTimedOut=true;QCoreApplication::exit(5);});
    }catch(const std::exception& e){
        if(auto* tray=qApp->findChild<QSystemTrayIcon*>("ubSystemTray"))tray->hide();
        std::cerr<<e.what()<<std::endl;QCoreApplication::exit(1);
    }
}
int main(int argc,char** argv){
    const auto platform=qEnvironmentVariable("QT_QPA_PLATFORM");if(platform!="offscreen"&&platform!="windows")return 2;
    Q_INIT_RESOURCE(OpenBoard);UBApplication app("OpenBoard-tray-tests",argc,argv);
    QFontDatabase::addApplicationFont("C:/Windows/Fonts/msyh.ttc");QFontDatabase::addApplicationFont("C:/Windows/Fonts/segoeui.ttf");
    QApplication::setFont(QFont("Microsoft YaHei UI",9));
    const auto profile=qEnvironmentVariable("OPENBOARD_PASTE_TEST_PROFILE");
    if(profile.isEmpty()||QDir::cleanPath(UBSettings::userDataDirectory())!=QDir::cleanPath(profile))return 2;
    UBSettings::settings()->appStartupHintsEnabled->setBool(false);UBSettings::settings()->setValue("App/LastStartupHintsVersion",QCoreApplication::applicationVersion());UBSettings::settings()->appStartupBehavior->set(UBSettings::ShowDocumentHistory);
    QTimer::singleShot(500,qApp,ready);QTimer::singleShot(90000,qApp,[]{QCoreApplication::exit(4);});
    const int result=app.exec("");
    const bool passed=result==0&&lifecycleCompleted&&!lifecycleTimedOut;
    std::cout<<(passed?"PASS ":"FAIL ")<<"tray exit naturally returned from exec; result="<<result<<std::endl;
    app.cleanup();return passed?0:1;
}
