// Regression must return from QApplication::exec and run normal cleanup.
// Never use std::_Exit to declare a successful exit: it masks quit vetoes.
#define main oldPasteMain
#define runTests oldPasteTests
#define runWhenReady oldPasteReady
#include "paste_position_native.cpp"
#undef main
#undef runTests
#undef runWhenReady
#include <QSystemTrayIcon>
#include <QFileDialog>
#include <windows.h>
#include "domain/UBGraphicsTextItem.h"
#include "podcast/UBPodcastController.h"
static bool requested=false,finished=false,deadline=false,failed=false,aboutQuit=false;
static QString documentPath;

static void checkRecordingGuard()
{
    auto *main=UBApplication::mainWindow;
    auto *recorder=UBPodcastController::instance();
    const auto output=QDir(qEnvironmentVariable("OPENBOARD_PASTE_TEST_PROFILE")).filePath("exit-guard.mp4");
    recorder->toggleRecordingPalette(true);
    recorder->selectAudioSourceMode(UBPodcastController::NoAudio);
    recorder->start();
    check(recorder->recordingState()==UBPodcastController::Recording,"silent synthetic board recording starts");
    main->close();
    check(!UBApplication::isClosing&&main->isVisible()
            &&recorder->recordingState()==UBPodcastController::Recording,
            "closing the title bar leaves the recording and source window intact");
    QEventLoop capture;
    QTimer::singleShot(650,&capture,&QEventLoop::quit);
    capture.exec();
    recorder->pause();
    check(recorder->recordingState()==UBPodcastController::Paused,"synthetic recording pauses");
    main->actionQuit->trigger();
    check(!UBApplication::isClosing&&main->isVisible()
            &&recorder->recordingState()==UBPodcastController::Paused,
            "menu exit does not discard a paused recording");
    QTimer::singleShot(500,&capture,&QEventLoop::quit);
    capture.exec();
    recorder->unpause();
    check(recorder->recordingState()==UBPodcastController::Recording,"synthetic recording resumes");
    UBApplication::boardController->activeScene()->addText("SECOND-VIDEO-FRAME",QPointF(50,90));
    QTimer::singleShot(550,&capture,&QEventLoop::quit);
    capture.exec();
    recorder->pause();
    check(recorder->recordingState()==UBPodcastController::Paused,"synthetic recording pauses again before saving");
    QTimer::singleShot(650,&capture,&QEventLoop::quit);
    capture.exec();

    QEventLoop finish;
    bool keptSaveDialog=false;
    const auto completed=QObject::connect(recorder,&UBPodcastController::recordingStateChanged,&finish,
            [&](auto state){if(state==UBPodcastController::Stopped)finish.quit();});
    QTimer saveDriver;
    QObject::connect(&saveDriver,&QTimer::timeout,&finish,[&] {
        auto *save=qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
        if(!save||save->objectName()!="recordingSaveDialog")return;
        saveDriver.stop();
        main->close();
        keptSaveDialog=!UBApplication::isClosing&&QApplication::activeModalWidget()==save
                &&recorder->recordingState()==UBPodcastController::Stopping;
        save->setDirectory(QFileInfo(output).absolutePath());
        // The already visible Qt file dialog may keep the original filename
        // when selectFile() changes directories. Enter the name as a user
        // would, so the assertions never rely on the suggested save name.
        auto *fileName=save->findChild<QLineEdit*>("fileNameEdit");
        if(fileName)fileName->setText(QFileInfo(output).fileName());
        static_cast<QDialog *>(save)->accept();
    });
    saveDriver.start(40);
    QTimer::singleShot(10000,&finish,&QEventLoop::quit);
    recorder->stop();
    finish.exec();
    QObject::disconnect(completed);
    std::cout<<"Recording save: dialog protected="<<keptSaveDialog
             <<"; state="<<recorder->recordingState()
             <<"; output bytes="<<QFileInfo(output).size()<<std::endl;
    check(keptSaveDialog&&recorder->recordingState()==UBPodcastController::Stopped
            &&QFileInfo(output).size()>0,"the save dialog stays available and video is saved before exit is allowed");
}
static void requestExit()
{
    auto* main=UBApplication::mainWindow;
    auto* tray=qApp->findChild<QSystemTrayIcon*>("ubSystemTray");
    if(!tray||!QSystemTrayIcon::isSystemTrayAvailable())throw std::runtime_error("real Windows tray required");
    UBApplication::boardController->paletteManager()->tipsPalette()->hide();
    auto* board=UBApplication::boardController;
    UBApplication::applicationController->showBoard();
    const auto mode=qEnvironmentVariable("OPENBOARD_TRAY_EXIT_CASE");
    board->addScene();board->activeScene()->addText("TRAY-EXIT-PERSIST-"+mode,QPointF(0,0));
    documentPath=board->selectedDocument()->persistencePath();
    if(mode=="history"||mode=="history-close")UBApplication::applicationController->showDocument();
    if(mode=="hidden")main->hide();
    if(mode=="minimized")main->showMinimized();
    if(mode=="modal-close"){
        QDialog dialog(main);
        dialog.setModal(true);
        dialog.show();
        settle();
        main->close();
        check(dialog.isVisible()&&main->isVisible()&&!UBApplication::isClosing,"close cannot bypass an open modal dialog");
        dialog.close();
    }
    if(mode=="recording-guard")checkRecordingGuard();
    requested=true;
    QTimer::singleShot(5000,qApp,[]{
        deadline=true;
        std::cerr<<"FAIL quit did not return naturally; isClosing="<<UBApplication::isClosing
                 <<" visible="<<UBApplication::mainWindow->isVisible()<<std::endl;
        // Only a failed isolated fixture uses exit() to stop its watchdog.
        QCoreApplication::exit(5);
    });
    auto* menu=tray->contextMenu();auto* exit=menu->findChild<QAction*>("ubTrayExit");
    if(!exit||!exit->isEnabled())throw std::runtime_error("exit command not available");
    if(mode=="native-menu"||mode=="nested-menu"){
        if(mode=="native-menu")menu->popup(main->mapToGlobal(QPoint(180,180)));
        QTimer::singleShot(100,menu,[menu,exit]{
            menu->setActiveAction(exit);
            QKeyEvent press(QEvent::KeyPress,Qt::Key_Return,Qt::NoModifier);
            QApplication::sendEvent(menu,&press);
        });
        if(mode=="nested-menu")menu->exec(main->mapToGlobal(QPoint(180,180)));
    }else if(mode=="application-quit")main->actionQuit->trigger();
    else if(mode=="native-close"||mode=="history-close")
        SendMessageW(reinterpret_cast<HWND>(main->winId()),WM_SYSCOMMAND,SC_CLOSE,0);
    else if(mode=="window-close"||mode=="modal-close"||mode=="recording-guard")main->close();
    else exit->trigger();
    finished=true;
}
static void ready(){
    if(QThread::currentThread()->loopLevel()==0||!UBApplication::boardController||!UBApplication::boardController->activeScene()){QTimer::singleShot(100,qApp,ready);return;}
    try{requestExit();}catch(const std::exception& e){
        failed=true;std::cerr<<e.what()<<std::endl;
        if(auto* tray=qApp->findChild<QSystemTrayIcon*>("ubSystemTray"))tray->hide();
        QCoreApplication::exit(6);
    }
}
int main(int argc,char** argv){
    if(qEnvironmentVariable("QT_QPA_PLATFORM")!="windows")return 2;
    if(qEnvironmentVariable("OPENBOARD_TRAY_EXIT_CASE")=="recording-guard")
        QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    Q_INIT_RESOURCE(OpenBoard);UBApplication app("OpenBoard-tray-exit-test",argc,argv);
    QFontDatabase::addApplicationFont("C:/Windows/Fonts/msyh.ttc");
    const auto profile=qEnvironmentVariable("OPENBOARD_PASTE_TEST_PROFILE");
    if(profile.isEmpty()||QDir::cleanPath(UBSettings::userDataDirectory())!=QDir::cleanPath(profile))return 2;
    UBSettings::settings()->appStartupHintsEnabled->setBool(false);
    UBSettings::settings()->setValue("App/LastStartupHintsVersion",QCoreApplication::applicationVersion());
    UBSettings::settings()->appStartupBehavior->set(UBSettings::ShowDocumentHistory);
    QObject::connect(&app,&QCoreApplication::aboutToQuit,[]{aboutQuit=true;});
    QTimer::singleShot(400,qApp,ready);
    const int result=app.exec("");
    bool saved=false;
    for(const auto& name:QDir(documentPath).entryList({"page*.svg"},QDir::Files)){
        QFile file(documentPath+"/"+name);if(file.open(QIODevice::ReadOnly)&&file.readAll().contains("TRAY-EXIT-PERSIST-"+qgetenv("OPENBOARD_TRAY_EXIT_CASE")))saved=true;
    }
    const bool passed=requested&&finished&&!failed&&!deadline&&result==0&&aboutQuit&&saved;
    std::cout<<(passed?"PASS ":"FAIL ")<<"natural exec return, aboutToQuit and unsaved page persisted; case="
             <<qEnvironmentVariable("OPENBOARD_TRAY_EXIT_CASE").toStdString()<<" result="<<result<<" saved="<<saved<<std::endl;
    app.cleanup();
    return passed?0:1;
}
