// Observe backing-store pixels, never grab()/render() before checking: those
// calls themselves repair the stale frame this regression is meant to detect.
#define main oldPasteMain
#define runTests oldPasteTests
#define runWhenReady oldPasteReady
#include "paste_position_native.cpp"
#undef main
#undef runTests
#undef runWhenReady
#include <QBackingStore>

static QColor displayedPixel(QGraphicsView* view, const QPoint& point)
{
    auto* store=view->window()->backingStore();
    if(!store || store->paintDevice()->devType()!=QInternal::Image)
        throw std::runtime_error("isolated image backing store required");
    const QImage& frame=*static_cast<QImage*>(store->paintDevice());
    const QPoint logical=view->viewport()->mapTo(view->window(),point);
    const QPoint pixel=logical*frame.devicePixelRatio();
    if(!frame.rect().contains(pixel))throw std::runtime_error("sample lies outside backing store");
    return frame.pixelColor(pixel);
}
static bool red(QColor color){return color.red()>170&&color.green()<80&&color.blue()<110;}
static void tests()
{
    auto* board=UBApplication::boardController;auto* main=UBApplication::mainWindow;
    UBApplication::applicationController->showBoard();board->paletteManager()->tipsPalette()->hide();
    main->resize(1300,900);board->addScene();settle();
    auto scene=board->activeScene();auto* view=board->controlView();auto* stack=UBApplication::undoStack.data();
    QGraphicsView mirror(scene.get());mirror.resize(520,400);mirror.setBackgroundBrush(Qt::white);mirror.show();
    QImage image(220,160,QImage::Format_RGB32);image.fill(QColor(210,40,60));
    for(int mode=0;mode<3;++mode){
        if(mode==0)board->setBorderlessPageSize(true);
        if(mode==1)board->setWidePageSize(true);
        if(mode==2)board->setRegularPageSize(true);
        for(qreal zoom:{.5,1.,2.}){
            view->setTransform(QTransform::fromScale(zoom,zoom));
            view->centerOn(mode==0?QPointF(1900,-1500):QPointF(-1100,900));settle();
            const QPoint sample=view->viewport()->rect().center();movePointer(view->viewport(),sample);
            mirror.setSceneRect(view->sceneRect());mirror.setTransform(view->transform());mirror.centerOn(view->mapToScene(sample));settle();
            const QPoint mirrorSample=mirror.mapFromScene(view->mapToScene(sample));
            check(mirror.viewport()->rect().contains(mirrorSample),"second view really covers the pasted scene position");
            const QColor mirrorBlank=displayedPixel(&mirror,mirrorSample);
            const QColor blank=displayedPixel(view,sample);const int before=stack->index();
            // Suppress Qt's implicit changed delivery, modeling delayed damage
            // while keeping the real client, item, clipboard and paint paths.
            scene->blockSignals(true);
            auto* added=pasteImage(board,image);
            check(added&&near(added->sceneBoundingRect().center(),view->mapToScene(sample)),"panned paste is located at the visible pointer");
            check(red(displayedPixel(view,sample)),"paste reaches visible pixels immediately without wheel/focus/render");
            check(red(displayedPixel(&mirror,mirrorSample)),"paste immediately updates a second visible view too");
            check(stack->index()==before+1,"paste adds only one history entry");
            settle();check(red(displayedPixel(view,sample)),"pasted image stays visible after deferred geometry commits");
            const int beforeClear=stack->index();board->clearScene();
            check(pictures(scene).isEmpty(),"clear removes raster content from the actual scene");
            check(displayedPixel(view,sample)==blank,"clear removes the displayed image immediately without wheel/focus/render");
            check(displayedPixel(&mirror,mirrorSample)==mirrorBlank,"clear immediately removes stale image pixels from the second view");
            check(stack->index()==beforeClear+1,"clear remains a single undoable operation");
            board->undo();check(red(displayedPixel(view,sample)),"undo clear immediately restores image pixels");
            board->redo();check(displayedPixel(view,sample)==blank,"redo clear immediately removes image pixels");
            scene->blockSignals(false);settle();
        }
    }
    board->setBorderlessPageSize(true);view->setTransform(QTransform());view->centerOn(1800,-1200);settle();
    const QPoint sample=view->viewport()->rect().center();movePointer(view->viewport(),sample);
    const int count=pictures(scene).size();const int history=stack->index();
    auto* mixed=new QMimeData;mixed->setImageData(image);
    // Both additional formats must be ignored when clipboard pixels exist.
    mixed->setHtml("<img src=\"http://127.0.0.1:9/never-download.png\"/>");
    mixed->setUrls({QUrl("http://127.0.0.1:9/never-download.png")});
    QApplication::clipboard()->setMimeData(mixed);board->paste();
    check(pictures(scene).size()==count+1,"mixed image/HTML/URL clipboard uses local pixels synchronously");
    check(red(displayedPixel(view,sample)),"mixed clipboard pixels are visible immediately on the unbounded canvas");
    check(stack->index()==history+1,"mixed clipboard creates exactly one undoable image, no remote duplicate");
    const QString output=qEnvironmentVariable("OPENBOARD_FILL_TEST_OUTPUT");
    if(!output.isEmpty())main->grab().save(output+"/borderless-image-visible.png");
    board->clearSceneItems();check(!red(displayedPixel(view,sample)),"clear items uses the same immediate visible refresh");
    // No repaint loop is added to normal writing or idle time.
    int paints=0;QObject observer;
    class Counter:public QObject {public:int* value;bool eventFilter(QObject*,QEvent* e)override{if(e->type()==QEvent::Paint)++*value;return false;}} counter;
    counter.value=&paints;view->viewport()->installEventFilter(&counter);settle();paints=0;
    QEventLoop idle;QTimer::singleShot(150,&idle,&QEventLoop::quit);idle.exec();
    check(paints==0,"idle canvas has no continuous refresh timer");
    if(!output.isEmpty())main->grab().save(output+"/borderless-image-cleared.png");
    std::cout<<"PASS "<<checks<<" image backing-store refresh checks"<<std::endl;
}
static void ready(){
    if(QThread::currentThread()->loopLevel()==0||!UBApplication::boardController||!UBApplication::boardController->activeScene()){QTimer::singleShot(100,qApp,ready);return;}
    try{tests();std::_Exit(0);}catch(const std::exception& e){std::cerr<<e.what()<<std::endl;std::_Exit(1);}
}
int main(int argc,char** argv){
    if(qEnvironmentVariable("QT_QPA_PLATFORM")!="offscreen")return 2;
    Q_INIT_RESOURCE(OpenBoard);UBApplication app("OpenBoard-image-refresh-tests",argc,argv);
    QFontDatabase::addApplicationFont("C:/Windows/Fonts/msyh.ttc");QFontDatabase::addApplicationFont("C:/Windows/Fonts/segoeui.ttf");
    QApplication::setFont(QFont("Microsoft YaHei UI",9));
    const auto profile=qEnvironmentVariable("OPENBOARD_PASTE_TEST_PROFILE");
    if(profile.isEmpty()||QDir::cleanPath(UBSettings::userDataDirectory())!=QDir::cleanPath(profile))return 2;
    UBSettings::settings()->appStartupHintsEnabled->setBool(false);UBSettings::settings()->appStartupBehavior->set(UBSettings::ShowDocumentHistory);
    QTimer::singleShot(400,qApp,ready);QTimer::singleShot(90000,qApp,[]{std::_Exit(4);});return app.exec("");
}
