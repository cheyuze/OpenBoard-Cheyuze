// Regression: never save a blank or partially parsed page over a damaged
// document. Work only in a new, isolated profile, across two real relaunches.
#include <QtWidgets>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif
#include "adaptors/UBExportFullPDF.h"
#include "document/UBDocumentController.h"
#include "document/UBDocument.h"
#include "gui/UBCachePropertiesWidget.h"
#include "core/UBApplicationController.h"
#include "domain/UBGraphicsTextItem.h"
#include "tools/UBGraphicsCache.h"
#include <QProcess>
#include <iostream>
#include "core/UBApplication.h"
#include "core/UBSettings.h"
#include "core/UBPersistenceManager.h"
#include "board/UBBoardController.h"
#include "document/UBDocumentProxy.h"
#include "domain/UBGraphicsScene.h"
#include "gui/UBMainWindow.h"

static void require(bool ok, const char *message)
{
    std::cout << (ok ? "PASS " : "FAIL ") << message << std::endl;
    if (!ok) std::_Exit(1);
}

static bool verified = false;

static QByteArray snapshot(const QString& path)
{
    QFile input(path);
    require(input.open(QIODevice::ReadOnly), "read page snapshot");
    return input.readAll();
}

static void checkWriteProtection(UBBoardController* board)
{
    const auto doc = board->selectedDocument();
    const auto path = doc->persistencePath() + "/page000.svg";
    const auto before = snapshot(path);
    const auto copy = UBPersistenceManager::persistenceManager()->duplicateDocument(doc);
    require(copy && copy != doc && copy->pageCount() == doc->pageCount(), "document copied");
    require(snapshot(path) == before, "duplicate did not alter the source");
    require(snapshot(copy->persistencePath() + "/page000.svg") != before,
            "new identity assigned to copy only");
#ifdef Q_OS_WIN
    const auto native = QDir::toNativeSeparators(path).toStdWString();
    HANDLE lock = CreateFileW(native.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    require(lock != INVALID_HANDLE_VALUE, "blocked replacement of a synthetic page");
    board->activeScene()->addText("WRITE-RETRY", QPointF(100, 100));
    board->activeScene()->setModified(true);
    board->persistCurrentScene(false, true);
    CloseHandle(lock);
    require(snapshot(path) == before && board->activeScene()->isModified(),
            "failed save kept previous page and allowed retry");
    board->persistCurrentScene(false, true);
    require(snapshot(path) != before && !board->activeScene()->isModified(),
            "retry committed new content");
#endif
}

static void checkExport(const std::shared_ptr<UBDocumentProxy>& proxy, const QString& profile,
                        bool readable)
{
    const auto path = profile + "/output.pdf";
    const QByteArray original("previous file");
    QFile result(path);
    require(result.open(QIODevice::WriteOnly) && result.write(original) == original.size(),
            "created synthetic export target");
    result.close();
    UBExportFullPDF exporter;
    for (bool merge : {false, true}) {
        UBSettings::settings()->pdfUsePDFMerger->setBool(merge);
        require(exporter.persistsDocument(proxy, path) == readable, "PDF export status");
        require(result.open(QIODevice::ReadOnly), "open export target");
        const auto bytes = result.readAll();
        result.close();
        if (readable)
            require(bytes.startsWith("%PDF-") && bytes.contains("%%EOF"), "finished PDF");
        else
            require(bytes == original, "failed PDF export kept the previous file");
    }
}

static void verify(bool seed, const QString &tool, const QString &profile)
{
    auto *board = UBApplication::boardController;
    if (!board || !board->activeScene() || !UBApplication::mainWindow->isVisible()
        || QThread::currentThread()->loopLevel() == 0) {
        QTimer::singleShot(100, qApp, [=]{ verify(seed, tool, profile); });
        return;
    }
    auto doc = board->selectedDocument();
    auto page = board->activeScene();
    const bool spotlight = tool == "spotlight";
    const bool middle = tool == "middle";
    const bool allBad = tool == "all-bad";
    const int broken = middle ? 1 : 0;
    const int total = spotlight ? 28 : 3;
    QSettings expected(profile + "/test-only.ini", QSettings::IniFormat);
    if (seed) {
        for (int i = 0; i < total; ++i) {
            if (i)
                board->addScene();
            auto scene = board->activeScene();
            scene->addText(QStringLiteral("PAGE %1 : 测试").arg(i), QPointF(-150, -100));
            if (spotlight && i == 0)
                scene->addCache();
            scene->setModified(true);
            board->persistCurrentScene(false, true);
        }
        board->firstScene();
        UBPersistenceManager::persistenceManager()->persistDocumentMetadata(doc, true);
        UBSettings::settings()->save();
        expected.setValue("uuid", doc->uuid().toString());
        expected.setValue("path", doc->persistencePath());
        expected.sync();
        require(doc->pageCount() == total, "saved expected page count");
    } else {
        const auto folder = QFileInfo(expected.value("path").toString()).fileName();
        auto saved = UBPersistenceManager::persistenceManager()
            ->mDocumentTreeStructureModel->findDocumentByFolderName(folder);
        require(saved && saved->uuid().toString() == expected.value("uuid").toString(),
                "original document still in history");
        require(saved->pageCount() == total, "original numbering preserved");
        if (tool == "middle" || tool == "gone" || tool == "truncated" || tool == "all-bad") {
            UBDocument::getDocument(saved)->duplicatePage(broken);
            require(saved->pageCount() == total && board->activeScene() == page,
                    "failed duplicate did not shift pages");
            checkExport(saved, profile, false);
        }
        if (tool == "plain")
            checkExport(saved, profile, true);
        const auto check = [board](int n) {
            require(board->activeSceneIndex() == n, "correct page index");
            QString label;
            for (auto* item : board->activeScene()->items())
                if (auto* text = dynamic_cast<UBGraphicsTextItem*>(item))
                    label += text->toPlainText();
            require(label.contains(QStringLiteral("PAGE %1 :").arg(n)), "correct page text");
        };
        if (allBad) {
            require(saved != doc, "unreadable document did not replace new board");
            require(!board->openReadablePage(saved, 0), "all failed: explicit open rejected");
            require(board->activeScene() == page, "unsuccessful navigation keeps working page");
        } else {
            require(saved == doc, "automatic recovery opened the original document");
            check((spotlight || middle || tool == "plain") ? 0 : 1);
            if (tool == "plain") {
                checkWriteProtection(board);
                board->nextScene();
                check(1);
                board->firstScene();
                check(0);
            }
            else if (spotlight) {
                for (int i = 0; i < total; ++i) {
                    const int n = (i * 11) % total;
                    require(bool(board->setActiveDocumentScene(saved, n)), "jump");
                    check(n);
                }
                board->firstScene();
                check(0);
                bool found = false;
                for (auto* item : board->activeScene()->items())
                    found |= item->type() == UBGraphicsCache::Type;
                require(found, "spotlight restored after eviction");
                auto *properties = UBApplication::mainWindow->findChild<UBCachePropertiesWidget*>();
                require(properties && board->cacheIsVisible(), "spotlight controls on current page");
                for (int cycle = 0; cycle < 3; ++cycle) {
                    require(QMetaObject::invokeMethod(properties, "onCloseClicked", Qt::DirectConnection),
                            "close via spotlight controls");
                    require(!board->cacheIsVisible(), "spotlight closed");
                    board->activeScene()->addCache();
                    require(board->cacheIsVisible(), "re-add spotlight");
                }
                board->persistCurrentScene(false, true);
                auto document = UBDocument::getDocument(saved);
                document->movePage(0, total - 1);
                require(board->activeSceneIndex() == total - 1 && board->cacheIsVisible(),
                        "move active spotlight through uncached pages");
                document->movePage(total - 1, 0);
                check(0);
                board->duplicateScene(1);
                require(saved->pageCount() == total + 1, "duplicate neighbouring page");
                QTimer::singleShot(60, qApp, [saved, total] {
                    auto *box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
                    require(box && box->text().contains(saved->name()) && saved->pageCount() == total + 1,
                            "confirm only the duplicate in this isolated test");
                    for (auto *button : box->buttons())
                        if (box->buttonRole(button) == QMessageBox::YesRole) {
                            button->click();
                            return;
                        }
                });
                board->deleteScene(2);
                require(saved->pageCount() == total, "remove duplicate");
                board->firstScene();
                check(0);
            } else {
                require(!board->setActiveDocumentScene(saved, broken),
                        "exact page cannot return partial data or substitute a page");
                require(board->activeScene() == page, "failed exact lookup keeps the active scene");
                board->nextScene();
                check(2);
                board->previousScene();
                check(middle ? 0 : 1);
                UBApplication::applicationController->showDocument();
                QCoreApplication::processEvents(QEventLoop::AllEvents, 100);
                require(board->openReadablePage(saved, broken), "history fallback");
                UBApplication::applicationController->showBoard();
                check(broken + 1);
                board->firstScene();
                check(middle ? 0 : 1);
            }
        }
    }
    if (tool == "plain" && seed) {
        auto *manager = UBPersistenceManager::persistenceManager();
        for (int i = 0; i < total; ++i) {
            auto target = manager->loadDocumentScene(doc, i, false);
            target->addText(QString("FINAL-PAGE-%1").arg(i), QPointF(50, 130));
            target->setModified(true);
            manager->persistDocumentScene(doc, target, i, true, false);
        }
    }
    verified = true;
    UBApplication::mainWindow->actionQuit->trigger();
}

static void checkFixture(const QString& profile, const QString& tool, bool prepare)
{
    QSettings expected(profile + "/test-only.ini", QSettings::IniFormat);
    QDir folder(expected.value("path").toString());
    require(!QDir(profile).canonicalPath().isEmpty()
            && folder.canonicalPath().startsWith(QDir(profile).canonicalPath() + "/"),
            "isolated synthetic document");
    if (tool == "plain") {
        for (int n = 0; n < 3; ++n) {
            auto file = folder.filePath(QStringLiteral("page%1.svg").arg(n, 3, 10, QChar('0')));
            require(snapshot(file).contains(QString("FINAL-PAGE-%1").arg(n).toUtf8()),
                    "quit drained saved page data");
        }
        return;
    }
    if (tool == "spotlight")
        return;
    const int first = tool == "middle" ? 1 : 0;
    for (int n = first; n < (tool == "all-bad" ? 3 : first + 1); ++n) {
        const auto path = folder.filePath(QStringLiteral("page%1.svg").arg(n, 3, 10, QChar('0')));
        QFile page(path);
        const bool missing = tool == "middle" || tool == "gone";
        const auto key = QString::number(n);
        if (prepare) {
            require(page.open(QIODevice::ReadOnly), "open original synthetic page");
            QByteArray contents = page.readAll();
            page.close();
            require(page.rename(path + ".original"), "preserve original fixture");
            if (missing)
                continue;
            if (tool == "truncated")
                contents.truncate(contents.lastIndexOf("</svg>"));
            else if (tool == "invalid")
                contents = "<g><text>bad</text></g>";
            else
                contents.clear();
            QSaveFile file(path);
            require(file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size()
                    && file.commit(), "saved test fixture");
            expected.setValue(key, contents);
        } else if (missing) {
            require(!QFile::exists(path), "missing page was not recreated");
        } else {
            require(page.open(QIODevice::ReadOnly) && page.readAll() == expected.value(key).toByteArray(),
                    "damaged file unchanged after quit");
        }
    }
}

int main(int argc, char **argv)
{
    const QString profile = qEnvironmentVariable("OPENBOARD_PASTE_TEST_PROFILE");
    const QString tool = qEnvironmentVariable("OPENBOARD_AUDIT_CASE");
    if (qEnvironmentVariable("QT_QPA_PLATFORM") != "offscreen" || profile.isEmpty()
        || !QFileInfo(profile).fileName().startsWith("paste-position-profile-")
        || tool.isEmpty()) return 2;
    if (argc == 1) {
        QCoreApplication driver(argc, argv);
        if (QFileInfo::exists(profile)) return 2;
        for (const auto &phase: QStringList{"seed","restore","restore"}) {
            QProcess child;
            child.setProcessChannelMode(QProcess::ForwardedChannels);
            child.start(driver.applicationFilePath(), QStringList{phase});
            if (!child.waitForFinished(45000) || child.exitStatus() != QProcess::NormalExit || child.exitCode()) {
                std::cerr << "FAIL " << phase.toStdString() << ": " << child.exitCode() << std::endl;
                return 1;
            }
            checkFixture(profile, tool, phase == "seed");
            std::cout << "RESULT normal exit " << phase.toStdString() << std::endl;
        }
        return 0;
    }
    const bool seed = QString::fromLocal8Bit(argv[1]) == "seed";
    if (argc != 2 || seed == QFileInfo::exists(profile)) return 2;
    argc = 1;
    argv[1] = nullptr;
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    Q_INIT_RESOURCE(OpenBoard);
    UBApplication app("OpenBoard-isolated-recovery-test", argc, argv);
    if (QDir::cleanPath(UBSettings::userDataDirectory()) != QDir::cleanPath(profile)) return 2;
    UBSettings::settings()->appStartupHintsEnabled->setBool(false);
    if (seed) UBSettings::settings()->appStartupBehavior->set(UBSettings::RestoreLastDocument);
    QTimer::singleShot(800, qApp, [=]{ verify(seed, tool, profile); });
    QTimer::singleShot(30000, qApp, []{ std::_Exit(4); });
    const int result = app.exec("");
    app.cleanup();
    std::cout<<"RESULT cleaned up"<<std::endl;
    return verified ? result : 1;
}
