// SPDX-License-Identifier: GPL-3.0-or-later
// Exercises an isolated application with the same window/actions as the desktop client.
#include "frameworks/UBStringUtils.h"

static void waitUi(int ms) {
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

static void lessonChecks(UBBoardController *board, const QString& which)
{
    auto* main = UBApplication::mainWindow;
    auto* view = board->controlView();
    auto* port = view->viewport();
    auto* tools = UBDrawingController::drawingController();
    auto stack = [] { return UBApplication::undoStack.data(); };
    auto center = [&] { return view->viewportTransform().inverted().map(QPointF(port->width()/2.,port->height()/2.)); };
    auto route = [](QWidget *target, QEvent::Type type) {
        auto pos = target->rect().center();
        QMouseEvent e(type, pos, target->mapToGlobal(pos), Qt::LeftButton,
                      type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(target, &e);
    };
    auto wheel = [&](QWidget* target, QPoint pos, int amount, bool ctrl=true) {
        QWheelEvent e(pos, target->mapToGlobal(pos), {}, {0,amount}, Qt::NoButton,
                      ctrl?Qt::ControlModifier:Qt::NoModifier,Qt::NoScrollPhase,false);
        QApplication::sendEvent(target,&e);settle();
    };
    auto* nav = main->findChild<QWidget*>("ubBoardPageNavigationControl");
    auto* zoom = main->findChild<QWidget*>("ubBoardZoomControl");
    auto* label = main->findChild<QLabel*>("ubBoardZoomLabel");
    auto* undo = main->findChild<QWidget*>("ubBoardUndoRedoControl");
    auto* menu = main->findChild<QMenu*>("ubZoomPresetMenu");
    auto* settings = qobject_cast<QToolButton*>(main->boardToolBar->widgetForAction(main->actionMenu));
    auto* clearAll = main->findChild<QAction*>("actionClearAllPages");
    auto* fit = main->findChild<QAction*>("ubFitAllContent");
    check(nav && zoom && undo && label && menu && fit && clearAll, "board actions and status elements available");
    board->addScene();board->setBorderlessPageSize(true);board->zoomRestore();settle();
    auto page = board->activeScene();
    auto pageNo = board->activeSceneIndex();
    auto img = lesson().scaledToWidth(410,Qt::SmoothTransformation);
    if (which == "zoom") {
        check(!main->findChild<QSlider*>("ubBoardZoomSlider")
              && !main->findChild<QWidget*>("ubBoardZoomInButton")
              && !main->findChild<QWidget*>("ubBoardZoomOutButton"),"legacy zoom strip really removed");
        auto away = [&] { movePointer(port,port->rect().center());settle(); };
        away();waitUi(1550);
        check(!zoom->isVisible(),"no permanent zoom overlay");
        movePointer(port,port->rect().bottomRight()-QPoint(4,5));settle();
        check(zoom->isVisible() && label->text()=="100%","corner hover reveals current percentage");
        waitUi(1500);
        check(zoom->isVisible(),"remains visible while hovering");
        away();waitUi(840);
        check(!zoom->isVisible(),"moving off corner dismisses percentage");
        QPoint pos = port->rect().center()+QPoint(122,-74);
        auto anchor = view->mapToScene(pos);
        wheel(port,pos,120);
        check(zoom->isVisible() && board->currentZoom()>1. && label->text().endsWith("%")
                && label->text()!="100%","Ctrl+wheel brings up current percentage");
        check(QLineF(view->mapFromScene(anchor),pos).length()<3,"wheel preserves anchor");
        snapshot("20-zoom");
        waitUi(800);wheel(port,pos,120);waitUi(800);
        check(zoom->isVisible(),"repeated zoom extends timer");
        waitUi(900);
        check(!zoom->isVisible(),"automatic hide after last operation");
        wheel(port,pos,-120);
        auto before = board->currentZoom();
        wheel(label,label->rect().center(),120);
        check(board->currentZoom()>before,"Ctrl wheel keeps working over percentage");
        auto fixedCenter = center();
        route(label, QEvent::MouseButtonPress);
        route(label, QEvent::MouseButtonRelease);
        route(label, QEvent::MouseButtonDblClick);
        route(label, QEvent::MouseButtonRelease);
        waitUi(QApplication::doubleClickInterval()+120);
        check(!menu->isVisible() && label->text()=="100%" && qAbs(board->currentZoom()-1)<.001,
              "double-click resets zoom with no single-click menu");
        check(QLineF(fixedCenter,center()).length()*view->transform().m11()<3,"double click keeps view center");
        movePointer(port,port->rect().bottomRight()-QPoint(60,23));settle();
        route(label,QEvent::MouseButtonPress);
        route(label,QEvent::MouseButtonRelease);
        waitUi(QApplication::doubleClickInterval()+120);
        check(menu->isVisible() && zoom->isVisible(), "single click still opens zoom presets");
        menu->close();away();waitUi(1550);
        check(!zoom->isVisible(),"preset exit returns to clean view");
        wheel(port,pos,120,false);
        check(!zoom->isVisible(),"scrolling without Ctrl does not reveal zoom");
        auto end=port->rect().bottomRight()-QPoint(12,10);
        draw(view,end-QPoint(100,90),end);
        check(!zoom->isVisible(),"ink crossing corner does not trigger hot spot");
        for (int w: {1920,1440,1366,1024,854,800,768,720,640,560,480}) {
            main->resize(w,690);settle();
            auto box=nav->geometry();
            check(!box.intersects(undo->geometry()) && !box.intersects(zoom->geometry()),
                  "no lower-control overlap");
            check(nav->parentWidget()->rect().contains(box),"page nav fits window");
        }
        main->resize(1366,768);settle();
        view->centerOn(2500,-2100);settle();
        for (int i=0;i<10;++i) wheel(port,pos,-120,false);
        wheel(port,pos,120);
        const QPointF start=center();
        const double userZoom=board->currentZoom();
        movePointer(port,port->rect().center());
        auto* item=pasteImage(board,img);keyToView(view,Qt::Key_Return);
        auto rect=item->sceneBoundingRect();
        for (QSize size : {QSize(1160,665),QSize(2000,1080),QSize(750,600),QSize(1366,768)}) {
            main->resize(size);settle();
            qInfo()<<"CHECK center"<<start<<center()<<userZoom<<board->currentZoom();
            check(QLineF(start,center()).length()*view->transform().m11()<4,"resize preserves panned and zoomed center");
            check(qAbs(board->currentZoom()-userZoom)<.001,"resize preserves normalized zoom");
            check(rect==item->sceneBoundingRect(),"resize does not change image coordinates");
        }
        board->previousScene();settle();board->nextScene();settle();
        check(QLineF(start,center()).length()*view->transform().m11()<4,
              "reopening same page restores working area");
        view->centerOn(QPointF(0,0));settle();fit->trigger();settle();
        check(port->rect().contains(view->mapFromScene(rect).boundingRect()),"fit all finds offscreen image");
    }
    if (which=="history" || which=="stress") {
        movePointer(port,port->rect().center());
        auto* item=pasteImage(board,img);settle();
        const auto original=view->viewportTransform().mapRect(item->sceneBoundingRect());
        keyToView(view,Qt::Key_Left);
        keyToView(view,Qt::Key_Down,Qt::ShiftModifier);
        auto shifted=view->viewportTransform().mapRect(item->sceneBoundingRect());
        check(near(shifted.center(),original.center()+QPointF(-1,10)),
              "arrow keys nudge by 1 or 10 logical pixels");
        check(stack()->count()==1 && board->activeSceneIndex()==pageNo,"nudging stays in one paste step");
        auto pos=port->rect().center();
        draw(view,pos-QPoint(80,0),pos+QPoint(70,20));
        check(stack()->count()==2 && !preview(view),"first stroke committed after keyboard positioning");
        auto* history=stack();
        board->addScene();settle();
        auto second=board->activeScene();
        check(!stack()->canUndo() && second!=page && stack()!=history,"new page starts independent history");
        draw(view,pos-QPoint(120,10),pos+QPoint(0,40),true);
        check(!second->isEmpty() && stack()->canUndo(),"pen input on second page");
        main->actionUndo->trigger();settle();
        check(second->isEmpty() && stack()->canRedo(),"second page undo");
        board->previousScene();settle();
        check(board->activeScene()==page && history==stack() && stack()->index()==2,
              "page history recovered against the same scene");
        check(main->actionUndo->isEnabled() && !main->actionRedo->isEnabled(),"undo/redo buttons track active page");
        auto* undoButton=main->findChild<QToolButton*>("ubBoardUndoButton");
        check(undoButton && undoButton->isEnabled(),"floating undo is enabled");
        undoButton->click();settle();
        check(stack()->index()==1 && pictures(page).size()==1,"undo on first page removes stroke only");
        main->actionUndo->trigger();settle();
        check(pictures(page).isEmpty() && !stack()->canUndo(),"undo removes pasted picture");
        board->nextScene();settle();
        check(board->activeScene()==second && second->isEmpty() && stack()->canRedo(),
              "redo survives switching away from an empty page");
        main->actionRedo->trigger();settle();
        check(!second->isEmpty() && pictures(page).isEmpty(),"second page redo is isolated");
        board->previousScene();settle();
        main->actionRedo->trigger();settle();
        check(pictures(page).size()==1 && pictures(page).front()==item &&
              QLineF(shifted.center(),view->viewportTransform().mapRect(item->sceneBoundingRect()).center()).length()<3,
              "redo restores final nudged position");
        main->actionRedo->trigger();settle();
        check(stack()->index()==2,"redo restores handwriting separately");
        main->actionClearPage->trigger();settle();
        check(page->isEmpty() && !second->isEmpty(),"clear current page leaves other pages unchanged");
        board->nextScene();settle();board->previousScene();settle();
        main->actionUndo->trigger();settle();
        check(!page->isEmpty() && pictures(page).size()==1 && !second->isEmpty(),"undo clear after switching pages");
        if (which=="stress") {
            QPointer<QUndoStack> oldest = stack();
            for (int i=0;i<11;++i) {
                board->addScene();settle();
                check(!stack()->canUndo(),"fresh page never inherits commands");
                draw(view,pos+QPoint(i,0),pos+QPoint(i+75,60));
                if (i%3==0) {
                    movePointer(port,pos);
                    pasteImage(board,img);keyToView(view,Qt::Key_Return);
                    board->undo();settle();
                }
            }
            check(oldest.isNull(),"history eviction bounds inactive memory");
            for (int i=0;i<8;++i) {
                board->previousScene();settle();
                check(stack()->canUndo(),"recent page undo survived eviction");
                board->undo();settle();
                check(board->activeScene()->isEmpty(),"recent undo addresses visible scene");
                board->redo();settle();
            }
            board->setActiveDocumentScene(pageNo);settle();
            check(!stack()->canUndo() && pictures(board->activeScene()).size()==1,
                  "eviction retains saved content without stale commands");
        }
    }
    if (which=="sources") {
        auto *rec = UBPodcastController::instance();
        rec->toggleRecordingPalette(true);settle();
        UBPodcastRecordingPalette *strip = nullptr;
        for (auto *w:QApplication::topLevelWidgets())
            if (qobject_cast<UBPodcastRecordingPalette*>(w))
                strip=qobject_cast<UBPodcastRecordingPalette*>(w);
        check(strip && strip->isVisible(),"recording strip displayed");
        auto *status = strip->findChild<QLabel*>("recordingSource");
        auto *timer = strip->findChild<QLabel*>("recordingElapsed");
        check(status && timer, "recording source and elapsed time available");
        auto size=strip->size();
        for (int i=0;i<4;++i) {
            rec->selectAudioSourceMode(static_cast<UBPodcastController::AudioSourceMode>(i));settle();
            auto names=QStringList{"麦克风","电脑","麦克风＋电脑","无声"};
            check(status->text()=="白板 · "+names[i] && status->isVisible(),"label reflects selected sound");
            check(strip->size()==size && status->fontMetrics().horizontalAdvance(status->text())<=status->width(),
                "all modes fit without moving controls");
        }
        auto widgetRect=[](QWidget* w){return QRect(w->mapToGlobal(QPoint()),w->size());};
        for(int w:{1920,1440,1300,1024,720,560,480,1366}) {
            main->resize(w,760);settle();
            check(!widgetRect(strip).intersects(widgetRect(nav)) && !widgetRect(strip).intersects(widgetRect(zoom))
                  && !widgetRect(strip).intersects(widgetRect(undo)) && widgetRect(view).contains(widgetRect(strip)),
                  "recording strip leaves navigation and zoom available");
        }
        strip->grab().save(output+"/21-ready.png");
        rec->videoSizeActions().last()->setChecked(true);
        rec->start();waitUi(350);
        auto* enc=rec->findChild<UBAbstractVideoEncoder*>();
        check(enc&&rec->recordingState()==UBPodcastController::Recording,"silent source starts");
        QObject::disconnect(enc,SIGNAL(encodingFinished(bool)),rec,SLOT(encodingFinished(bool)));
        check(!status->isVisible() && timer->isVisible() && strip->size()==size,"timer only during recording");
        strip->grab().save(output+"/22-record.png");
        rec->pause();waitUi(170);
        check(status->isVisible() && status->text()=="已暂停" && strip->size()==size,"clear paused state");
        strip->grab().save(output+"/23-paused.png");
        rec->unpause();waitUi(220);
        check(!status->isVisible() && strip->size()==size,"compact state on resume");
        rec->pause();waitUi(120);
        rec->stop();enc->finishPendingRecording();settle();
        check(enc->lastErrorMessage().isEmpty(),"stopping from pause completes without encoder error");
    }
    if (which=="actions") {
        auto* toolbar=main->boardToolBar;
        check(settings && settings->menu(),"board settings submenu exists");
        check(settings->menu()->actions().contains(clearAll) && !toolbar->actions().contains(clearAll),
              "clear-all is only in settings");
        check(settings->menu()->actions().contains(fit) && menu->actions().contains(fit),
              "fit all reachable from two menus");
        check(clearAll->text().contains(QString::number(board->selectedDocument()->pageCount())),
              "clear-all names exact page count");
        check(main->actionErase->text()=="清本页" && main->actionAddDocumentToFavorites->text()=="收藏",
              "clear and favorites labels consistent");
        for (int w: {1920,1536,1366,1210,1024}) {
            main->resize(w,860);settle();
            QRect position = toolbar->actionGeometry(main->actionPodcast);
            auto* trigger = toolbar->widgetForAction(main->actionPodcast);
            const bool shown = trigger && trigger->isVisible();
            for(auto tool:{UBStylusTool::Marker,UBStylusTool::Eraser,UBStylusTool::Text,UBStylusTool::Hand,UBStylusTool::Selector,UBStylusTool::Line,UBStylusTool::Pen}) {
                tools->setStylusTool(tool);settle();
                const auto next=toolbar->actionGeometry(main->actionPodcast);
                if(tool==UBStylusTool::Text && w==1536) snapshot("24-text");
                if (position!=next) qInfo()<<"CHECK record x"<<w<<int(tool)<<position<<next;
                check((trigger && trigger->isVisible())==shown && (!shown || position.x()==next.x()),
                      "switching tools does not move recording");
            }
        }
        main->resize(1640,890);settle();
        draw(view,QPoint(320,310),QPoint(430,345));settle();
        auto* erase = qobject_cast<QToolButton*>(toolbar->widgetForAction(main->actionErase));
        check(erase && erase->isVisible() && erase->isEnabled(),"clear current page enabled after handwriting");
        erase->click();settle();
        check(page->isEmpty() && stack()->canUndo(),"single toolbar click clears and is undoable");
        main->actionUndo->trigger();settle();
        check(!page->isEmpty(),"undo restores cleared page");
        board->addScene();settle();
        auto page2=board->activeScene();
        movePointer(port,port->rect().center());
        pasteImage(board,img);keyToView(view,Qt::Key_Return);
        const int n = board->selectedDocument()->pageCount();
        for(bool confirm:{false,true}) {
            bool prompted=false;
            QTimer::singleShot(40,main,[&] {
                auto* box=qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
                if (!box) return;
                prompted=box->text().contains(QString::number(n)) && box->text().contains("无法撤销");
                for(auto* button:box->buttons()) {
                    if (box->buttonRole(button)==(confirm ? QMessageBox::YesRole : QMessageBox::NoRole)) {
                        button->click();
                        return;
                    }
                }
                box->reject();
            });
            clearAll->trigger();settle();
            check(prompted,"clear-all confirmation includes scope and permanence");
            if (!confirm)
                check(!page->isEmpty() && !page2->isEmpty() && stack()->canUndo(),
                      "cancel keeps pages and undo");
        }
        check(n==board->selectedDocument()->pageCount() && board->activeScene()->isEmpty()
            && !stack()->canUndo(),"confirmed clear retains pages without stale active undo");
        board->previousScene();settle();
        check(board->activeScene()->isEmpty() && !stack()->canUndo(),"clear purges inactive undo");
        check(UBStringUtils::fromUtcIsoDate("2026-06-15T10:14:00+08:00")==UBStringUtils::fromUtcIsoDate("2026-06-15T02:14:00Z")
           && UBStringUtils::fromUtcIsoDate("2026-06-15T02:14:00")==UBStringUtils::fromUtcIsoDate("2026-06-15T02:14:00ZZ"),
           "historical UTC and explicit-offset dates agree");
        const auto now=QDateTime::currentDateTime();
        check(UBStringUtils::toLittleEndian(now.toUTC())==QStringLiteral("今天 ")+now.toString("HH:mm"),
            "UTC shown as local time exactly once");
    }
    if (which=="lesson") {
        auto doc=board->selectedDocument();
        auto pages=UBDocument::getDocument(doc);
        auto pos=port->rect().center();
        movePointer(port,pos);pasteImage(board,img);keyToView(view,Qt::Key_Return);
        QPointer<QUndoStack> pictureHistory=stack();
        board->addScene();settle();
        draw(view,pos,pos+QPoint(80,30));
        auto second=board->activeScene();
        QPointer<QUndoStack> inkHistory=stack();
        pages->movePage(pageNo+1,pageNo);settle();
        check(second==board->activeScene() && inkHistory==stack() && board->activeSceneIndex()==pageNo,
              "history follows reordered page, not its page number");
        board->nextScene();settle();
        check(page==board->activeScene() && stack()==pictureHistory,"other page retains picture after reorder");
        board->undo();settle();
        check(page->isEmpty() && !second->isEmpty() && !pictures(second).size(),"undo after reorder is local");
        board->redo();settle();
        board->previousScene();settle();
        QTimer::singleShot(50,main,[] {
            if(auto* box=qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                for(auto* button:box->buttons())
                    if(box->buttonRole(button)==QMessageBox::YesRole) {button->click();return;}
                box->reject();
            }
        });
        pages->deletePages({pageNo+1});settle();
        check(board->activeScene()==second && stack()==inkHistory && stack()->canUndo(),
            "delete inactive page retains current history");
        check(pictureHistory.isNull(),"deleted page releases unused history immediately");
        view->centerOn(2350,-1540);settle();
        const auto focus = center();
        for (int i=0;i<12;++i) {
            main->resize(1121,661);settle();
            main->resize(1366,768);settle();
            board->previousScene();settle();
            board->nextScene();settle();
        }
        qInfo()<<"CHECK repeat center"<<focus<<center()<<view->transform().m11();
        check(QLineF(focus,center()).length()*view->transform().m11()<=3,
              "repeated resize and page changes do not accumulate drift");
        auto *create=main->findChild<QAction*>("actionBoardNewDocument");
        check(create,"create document action present");
        create->trigger();settle();
        check(board->selectedDocument()!=doc && !stack()->canUndo() && !stack()->canRedo(),
              "switching documents isolates undo and redo");
        board->setActiveDocumentScene(doc,pageNo,true);settle();
        check(!stack()->canUndo() && !board->activeScene()->isEmpty(),
              "returning from a different document keeps content but no old operations");
    }
    if (which=="keys") {
        QApplication::setActiveWindow(main);
        view->setFocus();settle();
        auto pos=port->rect().center();
        draw(view,pos-QPoint(90,45),pos+QPoint(40,75));
        board->addScene();settle();
        auto other=board->activeScene();
        movePointer(port,pos);
        pasteImage(board,img);keyToView(view,Qt::Key_Return);
        board->previousScene();settle();
        QApplication::setActiveWindow(main);
        view->setFocus();settle();
        check(stack()->canUndo() && !page->isEmpty(),"handwriting on earlier page ready to undo");
        qInfo()<<"CHECK key focus"<<QApplication::focusWidget()<<main->actionUndo->shortcut()<<main->actionUndo->isEnabled();
        keyToView(view,Qt::Key_Z,Qt::ControlModifier);
        check(page->isEmpty() && stack()->canRedo() && pictures(other).size()==1,
              "real Ctrl+Z removes only first-page stroke");
        keyToView(view,Qt::Key_Y,Qt::ControlModifier);
        check(!page->isEmpty() && stack()->canUndo() && pictures(other).size()==1,
              "real Ctrl+Y restores only first-page stroke");
        board->nextScene();settle();
        keyToView(view,Qt::Key_Z,Qt::ControlModifier);
        check(pictures(other).isEmpty() && !page->isEmpty(),"second page undo remains separate");
        auto *redo=main->findChild<QToolButton*>("ubBoardRedoButton");
        check(redo && redo->isEnabled(),"keyboard and button state synchronized");
        redo->click();settle();
        check(pictures(other).size()==1,"redo via button after keyboard undo");
    }
    std::cout << "PASS " << checks << " isolated lesson checks: " << which.toStdString() << std::endl;
}
