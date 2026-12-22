// Exercise the real last-document startup path, not an in-process page switch.
#include <QtWidgets>
#include <QProcess>
#include <iostream>
#include "core/UBApplication.h"
#include "core/UBSettings.h"
#include "core/UBPersistenceManager.h"
#include "board/UBBoardController.h"
#include "document/UBDocumentProxy.h"
#include "domain/UBGraphicsScene.h"
#include "gui/UBMainWindow.h"
#include "tools/UBGraphicsProtractor.h"
#include "tools/UBGraphicsRuler.h"
#include "tools/UBGraphicsTriangle.h"
#include "tools/UBGraphicsCompass.h"
#include "tools/UBGraphicsAxes.h"

static void require(bool ok, const char *message)
{
    std::cout << (ok ? "PASS " : "FAIL ") << message << std::endl;
    if (!ok) std::_Exit(1);
}

static bool verified = false;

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
    if (tool == "blank") {
        require(page->isEmpty(), "unused startup page is empty");
        verified = true;
        UBApplication::mainWindow->actionQuit->trigger();
        return;
    }
    const bool multiple = tool == "multiple";
    const bool all = tool == "all" || multiple;
    const auto expect = [&](const QString &name) {
        return all || name == tool || (tool == "quick" && name == "protractor");
    };
    if (seed) {
        if (multiple) board->addScene();
        page = board->activeScene();
        if (tool != "quick") page->setBackgroundGridSize(37);
        if (expect("protractor")) page->addProtractor({-220, -120});
        if (expect("ruler")) page->addRuler({-30, 240});
        if (expect("triangle")) page->addTriangle({250, -150});
        if (all) {
            page->addCompass({100, 100});
            page->addAxes({-360, 100});
        }
        require(page->isModified(), "adding an instrument marks the page for saving");
        if (tool != "quick") {
            board->persistCurrentScene(false, true);
            UBPersistenceManager::persistenceManager()->persistDocumentMetadata(doc, true);
            UBSettings::settings()->save();
        }
        QSettings expected(profile + "/test-only.ini", QSettings::IniFormat);
        expected.setValue("uuid", doc->uuid().toString());
        expected.setValue("page", board->activeSceneIndex());
        expected.sync();
        require(expected.status() == QSettings::NoError, "document and page identity recorded for verification");
    } else {
        QSettings expected(profile + "/test-only.ini", QSettings::IniFormat);
        require(doc->uuid().toString() == expected.value("uuid").toString()
                && doc->pageCount() == (multiple ? 2 : 1), "reopens the saved document, not a new board");
        // Last visited page is session-local. A first-page tool must load
        // during startup; the separate two-page case also checks navigation.
        if (multiple && board->activeSceneIndex() == 0)
            board->nextScene();
        require(board->activeSceneIndex() == expected.value("page").toInt(),
                "expected page is available");
        page = board->activeScene();
    }
    QMap<int,int> counts;
    for (auto *item: page->items())
        if (item->isVisible()) ++counts[item->type()];
    require(counts[UBGraphicsProtractor::Type] == int(expect("protractor"))
            && counts[UBGraphicsTriangle::Type] == int(expect("triangle"))
            && counts[UBGraphicsRuler::Type] == int(expect("ruler"))
            && counts[UBGraphicsCompass::Type] == int(all)
            && counts[UBGraphicsAxes::Type] == int(all), "expected measuring tools visible exactly once");
    require(!UBApplication::mainWindow->grab().isNull(), "board and tools rendered");
    verified = true;
    UBApplication::mainWindow->actionQuit->trigger();
}

int main(int argc, char **argv)
{
    const QString profile = qEnvironmentVariable("OPENBOARD_PASTE_TEST_PROFILE");
    const QString tool = qEnvironmentVariable("OPENBOARD_RESTORE_TOOL");
    if (qEnvironmentVariable("QT_QPA_PLATFORM") != "offscreen" || profile.isEmpty()
        || !QFileInfo(profile).fileName().startsWith("paste-position-profile-")
        || !QStringList({"protractor","ruler","triangle","all","multiple","blank","quick"}).contains(tool)) return 2;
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
            if (tool == "blank") {
                QDirIterator files(profile + "/document", {"page*.svg"}, QDir::Files, QDirIterator::Subdirectories);
                require(!files.hasNext(), "unused blank startup document is still discarded");
                return 0;
            }
        }
        return 0;
    }
    const bool seed = QString::fromLocal8Bit(argv[1]) == "seed";
    if (argc != 2 || seed == QFileInfo::exists(profile)) return 2;
    argc = 1;
    argv[1] = nullptr;
    Q_INIT_RESOURCE(OpenBoard);
    UBApplication app("OpenBoard-measurement-restore-tests", argc, argv);
    if (QDir::cleanPath(UBSettings::userDataDirectory()) != QDir::cleanPath(profile)) return 2;
    UBSettings::settings()->appStartupHintsEnabled->setBool(false);
    if (seed) UBSettings::settings()->appStartupBehavior->set(UBSettings::RestoreLastDocument);
    QTimer::singleShot(800, qApp, [=]{ verify(seed, tool, profile); });
    QTimer::singleShot(30000, qApp, []{ std::_Exit(4); });
    const int result = app.exec("");
    app.cleanup();
    return verified ? result : 1;
}
