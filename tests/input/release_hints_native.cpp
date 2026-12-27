#define main oldPasteMain
#define runTests oldPasteTests
#define runWhenReady oldPasteReady
#include "paste_position_native.cpp"
#undef main
#undef runTests
#undef runWhenReady
#include <QDesktopServices>
#include <QVersionNumber>

class ReleaseUrlReceiver : public QObject
{
    Q_OBJECT
public:
    QList<QUrl> urls;
public slots:
    void record(const QUrl& url) { urls << url; }
};

static QVariant javascript(QWebEnginePage* page, const QString& script)
{
    QEventLoop loop;QVariant result;bool completed=false;
    QTimer timer;timer.setSingleShot(true);QObject::connect(&timer,&QTimer::timeout,&loop,&QEventLoop::quit);
    page->runJavaScript(script,[&](const QVariant& value){result=value;completed=true;loop.quit();});
    timer.start(10000);loop.exec();
    check(completed,"embedded release page JavaScript completed");return result;
}
static void waitForRenderer(int ms = 200)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

static void activateLink(UBWebEngineView* web, int index)
{
    // Chromium requires a real gesture for custom schemes. Send it to the
    // offscreen renderer, never to the user's desktop.
    javascript(web->page(), QStringLiteral("document.links[%1].scrollIntoView({block:'nearest'});true").arg(index));
    waitForRenderer();
    const auto rect = javascript(web->page(), QStringLiteral(
        "(()=>{const r=document.links[%1].getBoundingClientRect();"
        "return [r.x+r.width/2,r.y+r.height/2]})()").arg(index)).toList();
    check(rect.size()==2, "link has a clickable target");
    QWidget* input = web->focusProxy() ? web->focusProxy() : web;
    const QPointF point(rect[0].toDouble(), rect[1].toDouble());
    QMouseEvent press(QEvent::MouseButtonPress, point, input->mapToGlobal(point.toPoint()),
                      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, point, input->mapToGlobal(point.toPoint()),
                        Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(input, &press);
    QApplication::sendEvent(input, &release);
    waitForRenderer(350);
}

static void tests()
{
    const QString version = QCoreApplication::applicationVersion();
    check(!version.isEmpty() && version == QString::fromLatin1(UBVERSION),
          "client version matches the qmake release definitions");
    auto* board = UBApplication::boardController;
    auto* main = UBApplication::mainWindow;
    UBApplication::applicationController->showBoard();
    main->resize(1440, 900);
    main->setAnimated(false);
    auto* palette = board->paletteManager()->tipsPalette();
    auto* settings = UBSettings::settings();
    palette->hide();
    settings->appStartupHintsEnabled->setBool(false);
    const QVersionNumber current = QVersionNumber::fromString(version);
    const QVersionNumber previous(current.majorVersion() - 1, 0, 0);
    const QVersionNumber next(current.majorVersion(), current.minorVersion(), current.microVersion() + 1);
    settings->setValue("App/LastStartupHintsVersion", previous.toString());
    palette->showAtStartup();
    settle();
    check(palette->isVisible(), "upgrade displays release notes even with recurring hints disabled");
    check(settings->value("App/LastStartupHintsVersion").toString() == version
          && !settings->appStartupHintsEnabled->get().toBool(), "version saved without resetting the user preference");
    auto* web = palette->findChild<UBWebEngineView*>();
    check(web, "real startup-hints web view exists");
    auto* page = web->page();
    QElapsedTimer ready;
    ready.start();
    while (ready.elapsed() < 20000) {
        if (javascript(page, "document.readyState==='complete' && !!document.querySelector('.groups')").toBool())
            break;
        waitForRenderer(120);
    }
    check(web->url().isLocalFile(), "loaded local notes");
    const QUrl original = web->url();
    const QString headline = javascript(page, "document.querySelector('h1').textContent").toString().trimmed();
    check(!headline.isEmpty() && javascript(page, "document.title").toString()
          == QStringLiteral("OpenBoard %1 · %2").arg(version, headline), "release headline and document title agree");
    check(javascript(page, "document.querySelector('.version').textContent").toString() == version, "version matches executable");
    check(javascript(page, R"JS(
        [...document.querySelectorAll('.group')].map(g =>
            g.querySelector('h3').textContent + ':' + g.querySelectorAll('a').length
        ).join('|') === 'M 组织:2|好未来:1'
        && document.querySelector('.email').textContent === 'cheyuze@gmail.com'
        && getComputedStyle(document.querySelector('.email')).userSelect === 'all'
        && document.querySelectorAll('a').length === 5
        && [...document.querySelectorAll('.feedback a')].every(a => a.getBoundingClientRect().bottom <= innerHeight)
        && document.documentElement.scrollWidth <= innerWidth
    )JS").toBool(), "both groups, form and selectable email visible above the fold");
    check(javascript(page, "performance.getEntriesByType('resource').every(r=>!/^https?:/.test(r.name))").toBool(),
          "offline page without remote asset loads");
    const auto output = qEnvironmentVariable("OPENBOARD_FILL_TEST_OUTPUT");
    check(!output.isEmpty(), "dedicated capture path configured");
    waitForRenderer(450);
    const QPixmap originalView = palette->grab();
    web->setFocus(Qt::TabFocusReason);
    waitForRenderer();
    javascript(page, "document.links[0].focus();true");
    QWidget* renderer = web->focusProxy() ? web->focusProxy() : web;
    for (int index = 1; index <= 4; ++index) {
        QKeyEvent press(QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier);
        QKeyEvent release(QEvent::KeyRelease, Qt::Key_Tab, Qt::NoModifier);
        QApplication::sendEvent(renderer, &press);
        QApplication::sendEvent(renderer, &release);
        waitForRenderer();
        const auto state = javascript(page, R"JS(
            (()=>{
                const a = document.activeElement, r = a.getBoundingClientRect();
                return [[...document.links].indexOf(a), a.tabIndex, r.top, r.bottom,
                        innerHeight, getComputedStyle(a).outlineStyle, document.hasFocus()];
            })()
        )JS").toList();
        qInfo() << "tab" << index << state;
        check(state.size()==7 && state[0].toInt()==index && state[1].toInt()==0
              && state[2].toDouble() >= -0.5 && state[3].toDouble() <= state[4].toInt()+0.5
              && state[5].toString()=="solid", "Tab places the visible focus ring on the next link");
    }
    check(originalView.save(output + "/hints-native-800.png"), "captured the native palette");
    const QStringList expected = {
        "mailto:cheyuze@gmail.com",
        "yach://yach.zhiyinlou.com/session/p2p?sessionid=285108440437788672",
        "https://yach-doc-shimo.zhiyinlou.com/forms/L9kBM1E4D6spX5qK/fill",
        "yach://yach.zhiyinlou.com/session/p2p?sessionid=864224662270378065",
        "https://xiwang.cheyuze.top"
    };
    ReleaseUrlReceiver receiver;
    for (const auto* scheme : {"https","yach","mailto"})
        QDesktopServices::setUrlHandler(scheme, &receiver, "record");
    for (int index = 0; index < expected.size(); ++index) {
        std::cout << "Link " << index << std::endl;
        check(javascript(page, QStringLiteral("document.links[%1].getAttribute('href')").arg(index)).toString()
              == expected[index], "literal link target matches the intended recipient");
        activateLink(web, index);
        // Chromium canonicalizes the bare workbench origin to a root path.
        const QUrl target(expected[index]);
        check(receiver.urls.size() == index + 1 && (receiver.urls.last() == target
              || (target.path().isEmpty() && receiver.urls.last() == QUrl(expected[index] + "/"))),
              "exact target reached the OS handler once");
        check(web->url() == original && palette->isVisible(), "user stays on the local notes");
    }
    for (const auto* scheme : {"https","yach","mailto"})
        QDesktopServices::unsetUrlHandler(scheme);
    javascript(page,"window.getSelection().removeAllRanges();document.activeElement.blur();window.scrollTo(0,0);true");
    if (qEnvironmentVariableIsSet("OPENBOARD_CAPTURE_LAYOUTS")) {
        // Verify the self-contained document at the actual host width,
        // at a narrow reading width and in a standalone desktop view.
        const auto previousSize = web->size();
        for (int width : {780,390,1440}) {
            web->setFixedSize(width, 460);
            waitForRenderer();
            const int height = javascript(page,"Math.ceil(document.querySelector('main').getBoundingClientRect().height)").toInt();
            check(height > 450 && height < 3500, "document height in expected range");
            web->setFixedHeight(height + 3);
            waitForRenderer(380);
            check(javascript(page, R"JS(
                document.documentElement.scrollWidth <= innerWidth &&
                [...document.links].every(a => {
                    const r = a.getBoundingClientRect();
                    return r.left >= 0 && r.right <= innerWidth && r.height >= 44
                })
            )JS").toBool(), "layout fits, accessible targets at all widths");
            check(web->grab().save(output + QStringLiteral("/hints-%1.png").arg(width)), "captured full notes");
        }
        web->setFixedSize(previousSize);
    }
    palette->hide();
    palette->showAtStartup();
    settle();
    check(!palette->isVisible(), "same version does not force another display");
    auto* nextTime = palette->findChild<QCheckBox*>();
    check(nextTime && !nextTime->isChecked(), "recurring checkbox stayed off");
    nextTime->setChecked(true);
    palette->showAtStartup();
    settle();
    check(palette->isVisible(), "explicit recurring option still works");
    check(UBStartupHintsPalette::shouldShowAtStartup(false, version, next.toString()), "future upgrades show once");
    std::cout << "PASS " << checks << " release hints native checks" << std::endl;
}
static void ready()
{
    if(QThread::currentThread()->loopLevel()==0||!UBApplication::boardController||!UBApplication::boardController->activeScene()){
        QTimer::singleShot(100,qApp,ready);return;
    }
    try{tests();std::_Exit(0);}catch(const std::exception& error){std::cerr<<error.what()<<std::endl;std::_Exit(1);}
}
int main(int argc,char** argv)
{
    if(qEnvironmentVariable("QT_QPA_PLATFORM")!="offscreen")return 2;
    Q_INIT_RESOURCE(OpenBoard);UBApplication app("OpenBoard-release-hints-tests",argc,argv);
    QFontDatabase::addApplicationFont("C:/Windows/Fonts/msyh.ttc");QFontDatabase::addApplicationFont("C:/Windows/Fonts/segoeui.ttf");
    QApplication::setFont(QFont("Microsoft YaHei UI",9));
    const auto profile=qEnvironmentVariable("OPENBOARD_PASTE_TEST_PROFILE");
    if(profile.isEmpty()||QDir::cleanPath(UBSettings::userDataDirectory())!=QDir::cleanPath(profile))return 2;
    UBSettings::settings()->appStartupHintsEnabled->setBool(false);UBSettings::settings()->appStartupBehavior->set(UBSettings::ShowDocumentHistory);
    QTimer::singleShot(500,qApp,ready);QTimer::singleShot(120000,qApp,[]{std::_Exit(4);});return app.exec("");
}
#include "release_hints_native.moc"
