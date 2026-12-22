// SPDX-License-Identifier: GPL-3.0-or-later
// Drive the actual sidebar in the isolated, offscreen Qt test application.
#define main oldPasteMain
#define runTests oldPasteTests
#define runWhenReady oldPasteReady
#include "paste_position_native.cpp"
#undef main
#undef runTests
#undef runWhenReady
#include "board/UBFeaturesController.h"
#include "gui/UBFeaturesWidget.h"
#include "gui/UBFeaturesActionBar.h"
#include "gui/UBRightPalette.h"
#include "domain/UBGraphicsMediaItem.h"
#include "domain/UBGraphicsWidgetItem.h"
#include <QWebEngineView>
#include <QWebEngineProfile>
#include <QWebEngineScriptCollection>
#include "web/UBWebController.h"
#include "podcast/UBPodcastController.h"
#include "tools/UBGraphicsRuler.h"

static QString output;
static void waitUi(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}
static void movingFiles(UBFeaturesController *controller)
{
    const QString samples = output + "/" + qEnvironmentVariable("OPENBOARD_AUDIT_CASE");
    const QString from = samples + "/素材";
    const QString into = samples + "/目标";
    check(QDir().mkpath(from) && QDir().mkpath(into), "isolated test folders");
    auto create = [](const QString &file, const QByteArray &text) {
        QFile f(file);
        check(f.open(QFile::NewOnly|QIODevice::WriteOnly) && f.write(text)==text.size(),"test asset");
    };
    auto contents = [](const QString &file) {
        QFile f(file);
        if (!f.open(QIODevice::ReadOnly)) return QByteArray();
        return f.readAll();
    };
    create(from+"/slide.png", "original");
    create(into+"/slide.png", "other");
    create(from+"/paper.png", "paper");
    const UBFeature source("/test/slide.png", {}, "slide.png", QUrl::fromLocalFile(from+"/slide.png"), FEATURE_IMAGE);
    const UBFeature paper("/test/paper.png", {}, "paper.png", QUrl::fromLocalFile(from+"/paper.png"), FEATURE_IMAGE);
    const UBFeature target("/test/target", {}, "target", QUrl::fromLocalFile(into), FEATURE_FOLDER);
    QList<UBFeature> data{source, paper, target};
    UBFeaturesModel model(&data, controller);
    check(!model.moveData(source,target,Qt::MoveAction,true) && data.size()==3
          && contents(from+"/slide.png")=="original" && contents(into+"/slide.png")=="other",
          "move conflict preserves both files and list");
    check(model.moveData(paper,target,Qt::MoveAction,true) && data.size()==3
          && contents(into+"/paper.png")=="paper" && !QFile::exists(from+"/paper.png"), "normal move updates item");
    const UBFeature trash("/test/trash", {}, "trash", QUrl::fromLocalFile(into), FEATURE_TRASH);
    check(model.moveData(source,trash,Qt::MoveAction,true) && contents(into+"/slide (2).png")=="original"
          && contents(into+"/slide.png")=="other", "trashed files with the same name stay distinct");
}

static void catalog()
{
    auto *board = UBApplication::boardController;
    auto *main = UBApplication::mainWindow;
    UBApplication::applicationController->showBoard();
    board->paletteManager()->tipsPalette()->hide();
    main->resize(1400,850);
    board->addScene();
    board->setBorderlessPageSize(true);
    auto *library=board->paletteManager()->featuresWidget();
    auto *dock=board->paletteManager()->rightPalette();
    auto *list=library->findChild<QListView*>("FeatureList");
    auto *search=library->findChild<UBFeaturesActionBar*>()->findChild<QLineEdit*>();
    QAction *open=nullptr;
    for (auto *a : main->boardToolBar->actions())
        if (a->text()=="库") open=a;
    check(open && library && list && search, "library action and view available");
    if (!library->isVisible() || dock->width()<100) open->trigger();
    waitUi(650);
    qInfo()<<"LIBRARY"<<dock->geometry()<<library->geometry()<<list->geometry()<<list->gridSize();
    check(library->isVisible() && list->isVisible(),"library opens from board toolbar");
    auto rows=[&] {
        QStringList labels;
        for (int i=0; i<list->model()->rowCount(); ++i)
            labels << list->model()->index(i,0).data().toString();
        return labels;
    };
    const auto openCategory=[&](QString path) {
        library->showRoot();
        settle();
        for (int row=0; row<list->model()->rowCount(); ++row) {
            const auto item=list->model()->index(row,0);
            if (!item.data(Qt::UserRole+1).value<UBFeature>().getFullVirtualPath().endsWith("/"+path))
                continue;
            list->pressed(item);
            settle();
            return;
        }
        throw std::runtime_error(("category not found: "+path).toStdString());
    };
    const auto show=[&](QString name) {
        qInfo()<<"CATEGORY"<<name<<rows();
        dock->grab().save(output+"/library-"+name+".png");
    };
    show("home");
    check(rows().contains("教学工具") && rows().contains("互动练习"), "clear teaching categories");
    auto featured=[&](int row) {
        return list->model()->index(row,0).data(Qt::UserRole+1).value<UBFeature>();
    };
    auto checkIcons=[&](int expected) {
        int themed=0;
        for(int i=0; i<list->model()->rowCount(); ++i) {
            const auto item = featured(i);
            if(item.themeIcon().isEmpty()) continue;
            const auto idx = list->model()->index(i,0);
            auto glyph = qvariant_cast<QIcon>(idx.data(Qt::DecorationRole));
            if (glyph.isNull() || glyph.pixmap(36,36).isNull())
                throw std::runtime_error(("Empty icon: "+item.themeIcon()).toStdString());
            ++themed;
        }
        qInfo()<<"THEMED"<<themed<<"expected"<<expected;
        check(themed==expected, "all packaged entries named and illustrated");
    };
    openCategory("Applications");
    show("apps");
    checkIcons(23);
    check(rows().contains("直尺") && rows().contains("三角尺") && rows().contains("计时器"),
          "native and interactive teaching tools identified");
    for (int i=0; i<rows().size(); ++i)
        check(!QStringList{"AnyEmbed.wgt","GoogleMaps.wgt","Html.wgt","VideoPicker.wgt"}.contains(featured(i).getName()),
              "retired widgets not offered");
    openCategory("Interactivities");
    show("activities");
    checkIcons(25);
    openCategory("Movies");
    show("videos");
    checkIcons(1);
    check(rows().contains("发布视频") && !rows().join("").contains("wannaworktogether"), "release video replaces the old sample");
    const auto video = featured(rows().indexOf("发布视频")).getFullPath();
    check(video.isLocalFile() && QFileInfo(video.toLocalFile()).size()==6517693, "local release video intact");
    library->showRoot();
    search->setText("尺");
    settle();
    show("search");
    check(rows().contains("直尺") && rows().contains("三角尺"),"one Han character matches local labels");
    search->setText("graphme");
    settle();
    check(rows().contains("函数绘图"),"original names remain searchable");
    search->setText("[");
    settle();
    check(rows().isEmpty(), "search does not interpret metacharacters");
    search->clear();
    settle();
    check(rows().contains("教学工具"), "clearing restores category view");
    const QUrl own = QUrl::fromLocalFile(output+"/Calculator.wgt");
    UBFeature userItem("/root/Applications/Calculator.wgt", QImage(), "自制题库", own, FEATURE_INTERACTIVE);
    check(userItem.getDisplayName()=="自制题库" && userItem.themeIcon().isEmpty(), "preserves user tools with identical file names");
    check(userItem.isDeletable(), "user library items still editable");
    movingFiles(library->getFeaturesController());

    board->centerOn(QPointF(20570,-15010));
    waitUi(150);
    auto *view=board->controlView();
    const QPointF center=view->mapToScene(view->viewport()->rect().center());
    check(center.manhattanLength()>8000, "board far from origin");
    const auto activate=[&](const QString &title) {
        int row=rows().indexOf(title);
        check(row>=0,"activation target exists");
        check(!featured(row).isDeletable(),"stock resource protected");
        list->activated(list->model()->index(row,0));
        settle();
    };
    openCategory("Applications");
    activate("直尺");
    bool ruler=false;
    for(auto *i: board->activeScene()->items())
        if(i->type()==UBGraphicsRuler::Type && QLineF(i->sceneBoundingRect().center(),center).length()<3)
            ruler=true;
    check(ruler, "ruler inserted in current view, not at document origin");
    openCategory("Movies");
    activate("发布视频");
    UBGraphicsMediaItem *media=nullptr;
    for(auto *i: board->activeScene()->items())
        if(auto *v=dynamic_cast<UBGraphicsMediaItem*>(i)) media=v;
    check(media && !media->isPlaying(), "video placed without autoplay");
    media->setMute(true);
    media->play();
    for(int i=0; i<60 && (!media->mediaDuration() || media->mediaPosition()<250); ++i) waitUi(100);
    qInfo()<<"RELEASE_VIDEO"<<media->mediaDuration()<<media->mediaPosition()<<media->isMuted()<<media->sceneBoundingRect()<<center;
    check(media->isMuted() && media->mediaDuration()>55000 && media->mediaDuration()<57000
          && media->mediaPosition()>0, "muted playback of the release video in a real board item");
    media->pause();
    const QRectF visible=view->mapToScene(view->viewport()->rect()).boundingRect();
    check(visible.contains(media->sceneBoundingRect()) && QLineF(center,media->sceneBoundingRect().center()).length()<2,
          "entire video centered in current view");
    media->setSelected(true);
    settle();
    view->viewport()->grab().save(output+"/video-selected.png");
    media->setTransform(QTransform::fromScale(.27,.27));
    const auto manual=media->sceneBoundingRect();
    media->stop();
    media->setMute(true);
    media->play();
    waitUi(380);
    check(media->sceneBoundingRect()==manual,"replay keeps manual geometry");
    media->stop();
    library->showRoot();
    check(rows().contains("教学工具") && search->text().isEmpty(), "library resets from any folder");
    auto addWidget=[&](QString label, QString shot, bool activity=false) {
        board->addScene();
        board->setBorderlessPageSize(true);
        board->centerOn({});
        openCategory(activity ? "Interactivities" : "Applications");
        activate(label);
        waitUi(1100);
        UBGraphicsWidgetItem *tool=nullptr;
        for (auto *i:board->activeScene()->items())
            if (auto *w=dynamic_cast<UBGraphicsWidgetItem*>(i)) tool=w;
        check(tool,"teaching widget inserted");
        tool->setSelected(true);
        settle();
        auto *web=qobject_cast<QWebEngineView*>(tool->widget());
        check(web, "teaching widget has a view");
        qInfo()<<"WIDGET"<<shot<<tool->mainHtml().toLocalFile().size()<<web->url().toLocalFile().size()
               <<web->title()<<web->url().fileName();
        web->grab().save(output + "/" + shot + ".png");
        return web;
    };
    const auto run=[](QWebEngineView *web, QString expression) {
        QEventLoop loop;
        QVariant result;
        web->page()->runJavaScript(expression, [&](QVariant value){ result=value; loop.quit(); });
        loop.exec();
        return result;
    };
    const auto scenario = qEnvironmentVariable("OPENBOARD_AUDIT_CASE");
    if (scenario=="graph") {
        QWebEngineScript checkErrors;
        checkErrors.setWorldId(QWebEngineScript::MainWorld);
        checkErrors.setInjectionPoint(QWebEngineScript::DocumentCreation);
        checkErrors.setSourceCode("window.obGraphErrors=[];window.addEventListener('error',e=>obGraphErrors.push(String(e.error?.stack||e.message)))");
        UBApplication::webController->webProfile()->scripts()->insert(checkErrors);
        auto *graph=addWidget("函数绘图","graph");
        qInfo()<<"GRAPH ERRORS"<<run(graph,"obGraphErrors.join(' / ')");
        check(run(graph,"obGraphErrors.length===0").toBool(),"graph initializes without script errors");
        qInfo()<<"GRAPH"<<run(graph,"document.body.innerText.slice(0,80)");
        const auto labels=run(graph,"(()=>{try{languages.set('zh');return 'ok'}catch(e){return e.stack}})()").toString();
        qInfo()<<"GRAPH LABELS"<<labels;
        check(labels=="ok", "every graph menu label is bound");
        check(run(graph,"document.querySelector('#functionsButton').textContent=='函数' && document.querySelector('#inputRapideButton').value=='绘制'").toBool(),
              "Chinese graph menu and submit button");
        run(graph,"document.querySelector('#inputRapide').value='x^2'; document.querySelector('#inputRapideButton').click()");
        waitUi(250);
        check(run(graph,"fct.list.length==1 && fct.list[0].f(3) === 9 && document.querySelector('#affichage canvas')?.width>0").toBool(),
              "quadratic drawn with correct value");
        graph->grab().save(output+"/quadratic.png");
        run(graph,"document.querySelector('#functionsButton').click()");
        waitUi(180);
        graph->grab().save(output+"/edit-graph.png");
        check(run(graph,"document.getElementById('menuFonctions').getBoundingClientRect().width > 0").toBool(),
              "function editor still reachable");
        run(graph,"window.dispatchEvent(new Event('resize'))");
        check(run(graph,"widget.initialized && !obGraphErrors.length && fct.list[0].f(-4)===16").toBool(),
              "graph survives a resize with its function intact");
        check(UBPodcastController::instance()->recordingState()==UBPodcastController::Stopped,
              "editing a graph never starts the recorder");
        return;
    }
    if (scenario=="utilities") {
        auto *note=addWidget("便签","note");
        run(note,R"(
            const txt=document.getElementById('txt');
            txt.textContent='课堂要点：面积与周长';
            txt.dispatchEvent(new Event('input'));
            document.getElementById('larger').click();
            document.getElementById('fold').click();
        )");
        check(run(note,"!txt.offsetWidth && document.getElementById('headtitle').innerText.includes('面积')").toBool(),
              "fold note to first line");
        run(note,"document.getElementById('fold').click()");
        waitUi(160);
        note->reload();
        waitUi(930);
        check(run(note,"document.getElementById('txt').innerText.includes('面积') && document.getElementById('txt').style.fontSize==='27px'").toBool(),
              "reload Chinese note and font size");
        note->grab().save(output+"/note-reloaded.png");
        auto *qr=addWidget("二维码","qr");
        run(qr,R"(
            document.getElementById('qrtext').value='课堂练习：圆与三角形 <3';
            document.getElementById('ok').click();
        )");
        waitUi(150);
        const auto data=run(qr,"document.querySelector('#codediv')?.src").toString().section(',',1);
        QImage png;
        check(png.loadFromData(QByteArray::fromBase64(data.toLatin1()),"PNG") && png.width()>=640
              && png.save(output+"/qr-code.png"), "local Chinese QR payload generated");
        qr->grab().save(output+"/qr-ready.png");
        check(run(qr,"document.querySelector('#edit').click(); !document.getElementById('form').hidden").toBool(),
              "return to QR editor");
        auto *math=addWidget("数学公式","math");
        run(math,R"(
            const tex = document.getElementById('input');
            tex.value='x^2+y^2=z^2';
            tex.dispatchEvent(new Event('input'));
        )");
        waitUi(320);
        check(run(math,"document.querySelector('#output img')?.naturalWidth>0 && document.querySelector('#output img').draggable").toBool(),
              "math input becomes a draggable vector image");
        auto *choice=addWidget("选择题","question",true);
        qInfo()<<"CHOICE LOCALE"<<run(choice,"window.sankore?.lang")<<choice->url().path().right(24);
        check(run(choice,"questionArray[0].text.includes('三角形') && questionArray[0].answers[1].text=='70°' && questionArray[0].rightAns=='2'").toBool(),
              "new Chinese choice question and answer agree");
        run(choice,"questionArray[0].text='自定义练习'; sankore.setPreference('qstArrayData',JSON.stringify(questionArray));");
        waitUi(160);
        choice->reload();
        waitUi(970);
        check(run(choice,"questionArray[0].text=='自定义练习' && document.body.innerText.includes('自定义练习')").toBool(),
              "saved teacher question is not replaced by the example");
        return;
    }
    const QStringList groups{"lessonone","lessontwo","lessonthree","lessonfour","lessonfive"};
    if (groups.contains(scenario)) {
        openCategory("Interactivities");
        const auto exercises = rows();
        for(int i=5*groups.indexOf(scenario);i<5*(groups.indexOf(scenario)+1);++i) {
            auto *web = addWidget(exercises.at(i),"activity-"+QString::number(i),true);
            const auto query=[&](const QString &js) { return run(web,js).toString(); };
            const auto label=query("document.querySelector('#toolbar .title,#wgt_name')?.textContent.trim()");
            const auto badge=query("document.getElementById('ob-teaching-controls')?'ok':'no'");
            const auto edit=query("document.querySelector('#toolbar [role=edit],#wgt_edit')?.innerText");
            const auto size=query("document.body.innerText.length");
            run(web,"document.querySelector('#toolbar [role=edit],#wgt_edit')?.click()");
            waitUi(360);
            const auto view=query("document.querySelector('#toolbar [role=view],#wgt_display')?.getBoundingClientRect().width > 0");
            run(web,"document.querySelector('#toolbar [role=view],#wgt_display')?.click()");
            waitUi(260);
            const auto restored=query("document.querySelector('#toolbar [role=edit],#wgt_edit')?.getBoundingClientRect().width > 0");
            qInfo()<<"LESSON TEST"<<i<<size<<badge<<(label==exercises.at(i))<<(edit.trimmed()=="编辑")<<view<<restored;
            check(size.toInt()>0 && badge=="ok" && label==exercises.at(i) && edit.trimmed()=="编辑",
                  "exercise content and localized toolbar loaded");
            check(view=="true" && restored=="true", "exercise switches to edit mode and back");
        }
        return;
    }
    auto *timer=addWidget("计时器","timer");
    check(run(timer,"document.getElementById('pausebutton').disabled").toBool(), "empty timer cannot start");
    run(timer,R"(
        const startButton=document.querySelector('#pausebutton');
        document.querySelectorAll('.unit .step')[2].click();
        startButton.click();
    )");
    waitUi(1250);
    run(timer,"startButton.click()");
    qInfo()<<"TIMER"<<run(timer,"document.body.innerText");
    check(run(timer,"document.querySelector('#seconds').textContent=='59' && startButton.textContent=='继续'").toBool(),"pause countdown after one second");
    waitUi(1140);
    check(run(timer,"document.querySelector('#seconds').textContent=='59'").toBool(),"pause freezes countdown");
    run(timer,"startButton.click()");
    waitUi(1080);
    check(run(timer,"document.querySelector('#seconds').textContent=='58'").toBool(),"resume countdown");
    run(timer,"document.querySelector('#resetbutton').click()");
    check(run(timer,"startButton.disabled && document.querySelector('#seconds').textContent=='00'").toBool(),"reset clears countdown");
    run(timer,"document.querySelectorAll('.unit .step')[2].click()");
    waitUi(180);
    timer->reload();
    waitUi(900);
    check(run(timer,"document.querySelector('#minutes')?.textContent=='01'").toBool(),
          "reload retains the minute set on the whiteboard");
    auto *calc=addWidget("计算器","calculator");
    qInfo()<<"CALCULATOR"<<run(calc,"document.body.innerText");
    check(run(calc,"document.querySelectorAll('.buttons button').length>12").toBool(),"calculator keys loaded");
    run(calc,R"(
        const key = txt => [...document.querySelectorAll('.buttons button')].find(b=>b.textContent.trim()==txt)
          .dispatchEvent(new MouseEvent('mousedown', {button:0, bubbles:true}));
        ['2','+','3','='].forEach(key);
    )");
    waitUi(130);
    qInfo()<<"CALC RESULT"<<run(calc,"document.querySelector('.front-screen').innerText");
    check(run(calc,"document.querySelector('.front-screen').innerText.includes('5')").toBool(),"calculator 2 + 3 = 5");
    check(run(calc,"document.body.offsetHeight <= innerHeight+1").toBool(),"calculator fits its panel");
    calc->grab().save(output+"/calculated.png");
    for (const QString &label : QStringList{"口算练习","选择题","数字排序"}) {
        auto *exercise=addWidget(label,QString::number(label.size())+label,true);
        qInfo()<<"ACTIVITY"<<run(exercise,"document.body.innerText.slice(0,120)")
              <<run(exercise,"[...document.querySelectorAll('#wgt_edit,#toolbar button,#wgt_reload,#wgt_name')].map(e=>e.id+e.innerText).join(' ')");
    }
}

static void whenReady()
{
    if (!UBApplication::boardController || !UBApplication::boardController->activeScene()) {
        QTimer::singleShot(100,qApp,whenReady);
        return;
    }
    try {
        output = qEnvironmentVariable("OPENBOARD_AUDIT_DIR");
        check(!output.isEmpty(), "library test outputs isolated");
        catalog();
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
    UBApplication app("OpenBoard-library-tests",argc,argv);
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
    return app.exec("");
}
