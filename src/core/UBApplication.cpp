/*
 * Copyright (C) 2015-2022 Département de l'Instruction Publique (DIP-SEM)
 *
 * Copyright (C) 2013 Open Education Foundation
 *
 * Copyright (C) 2010-2013 Groupement d'Intérêt Public pour
 * l'Education Numérique en Afrique (GIP ENA)
 *
 * This file is part of OpenBoard.
 *
 * OpenBoard is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, version 3 of the License,
 * with a specific linking exception for the OpenSSL project's
 * "OpenSSL" library (or with modified versions of it that use the
 * same license as the "OpenSSL" library).
 *
 * OpenBoard is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with OpenBoard. If not, see <http://www.gnu.org/licenses/>.
 */




#include "UBApplication.h"

#include <QtGui>
#include <QtXml>
#include <QFontDatabase>
#include <QStyleFactory>
#include <QSystemTrayIcon>

#include "frameworks/UBPlatformUtils.h"
#include "frameworks/UBFileSystemUtils.h"
#include "frameworks/UBStringUtils.h"

#include "UBSettings.h"
#include "UBSetting.h"
#include "UBPersistenceManager.h"
#include "UBDocumentManager.h"
#include "UBPreferencesController.h"
#include "UBIdleTimer.h"
#include "UBApplicationController.h"
#include "UBShortcutManager.h"

#include "board/UBBoardController.h"
#include "board/UBDrawingController.h"
#include "board/UBBoardView.h"
#include "board/UBBoardPaletteManager.h"
#include "web/UBWebController.h"

#include "document/UBDocumentController.h"
#include "document/UBDocumentProxy.h"
#include "domain/UBGraphicsScene.h"

#include "gui/UBMainWindow.h"
#include "gui/UBResources.h"
#include "gui/UBThumbnail.h"
#include "gui/UBStartupHintsPalette.h"

#include "ui_mainWindow.h"

#include "frameworks/UBCryptoUtils.h"
#include "tools/UBToolsManager.h"

#include "podcast/UBPodcastController.h"

#include "UBDisplayManager.h"
#include "core/memcheck.h"

QPointer<QUndoStack> UBApplication::undoStack;

UBDisplayManager* UBApplication::displayManager = nullptr;
UBApplicationController* UBApplication::applicationController = 0;
UBBoardController* UBApplication::boardController = 0;
UBWebController* UBApplication::webController = 0;
UBDocumentController* UBApplication::documentController = 0;

UBMainWindow* UBApplication::mainWindow = 0;

bool UBApplication::isClosing = false;

const QString UBApplication::mimeTypeUniboardDocument = QString("application/vnd.mnemis-uniboard-document");
const QString UBApplication::mimeTypeUniboardPage = QString("application/vnd.mnemis-uniboard-page");
const QString UBApplication::mimeTypeUniboardPageItem =  QString("application/vnd.mnemis-uniboard-page-item");
const QString UBApplication::mimeTypeUniboardPageThumbnail = QString("application/vnd.mnemis-uniboard-thumbnail");

QString UBApplication::fileToOpen = "";

#if defined(Q_OS_OSX) || defined(Q_OS_LINUX)
bool bIsMinimized = false;
#endif

QObject* UBApplication::staticMemoryCleaner = 0;


UBApplication::UBApplication(const QString &id, int &argc, char **argv) : SingleApplication(argc, argv, true)
  , mTabletCursorOverrideActive(false)
  , mPointerInputDevice(PointerInputDevice::Unknown)
  , mPreferencesController(NULL)
  , mApplicationTranslator(NULL)
  , mQtGuiTranslator(NULL)
{
    Q_UNUSED(id)
    staticMemoryCleaner = new QObject(0); // deleted in UBApplication destructor

    setOrganizationName("Open Education Foundation");
    setOrganizationDomain("oe-f.org");
    setApplicationName("OpenBoard");

#ifdef Q_OS_OSX
    // With Qt 6.9 on macOS 15 (at least), icons aren't shown in menus. This forces their display.
    QCoreApplication::setAttribute(Qt::AA_DontShowIconsInMenus, false);
#endif

    QString version = UBVERSION;
    if(version.endsWith("."))
        version = version.left(version.length()-1);
    setApplicationVersion(version);

    QStringList args = arguments();

    mIsVerbose = args.contains("-v")
        || args.contains("-verbose")
        || args.contains("verbose")
        || args.contains("-log")
        || args.contains("log");


    setupTranslators(args);

    UBResources::resources();

    if (!undoStack)
        undoStack = new QUndoStack(staticMemoryCleaner);

    UBPlatformUtils::init();

    UBSettings *settings = UBSettings::settings();

    connect(settings->appToolBarPositionedAtTop, SIGNAL(changed(QVariant)), this, SLOT(toolBarPositionChanged(QVariant)));
    connect(settings->appToolBarDisplayText, SIGNAL(changed(QVariant)), this, SLOT(toolBarDisplayTextChanged(QVariant)));
    connect(this, &SingleApplication::receivedMessage, this, &UBApplication::handleOpenMessage);
    updateProtoActionsState();

#ifndef Q_OS_OSX
    setWindowIcon(QIcon(":/images/OpenBoard.png"));
#endif

    setStyle("fusion");

    // Keep the application chrome and standard dialogs readable regardless of
    // the Windows light/dark theme.  Individual board backgrounds and custom
    // drawing colours are managed separately and are intentionally unaffected.
    QPalette lightPalette;
    lightPalette.setColor(QPalette::Window, QColor("#ffffff"));
    lightPalette.setColor(QPalette::WindowText, QColor("#202936"));
    lightPalette.setColor(QPalette::Base, QColor("#ffffff"));
    lightPalette.setColor(QPalette::AlternateBase, QColor("#f5f7fa"));
    lightPalette.setColor(QPalette::ToolTipBase, QColor("#ffffff"));
    lightPalette.setColor(QPalette::ToolTipText, QColor("#202936"));
    lightPalette.setColor(QPalette::Text, QColor("#202936"));
    lightPalette.setColor(QPalette::Button, QColor("#ffffff"));
    lightPalette.setColor(QPalette::ButtonText, QColor("#202936"));
    lightPalette.setColor(QPalette::BrightText, QColor("#ffffff"));
    lightPalette.setColor(QPalette::Highlight, QColor("#2563eb"));
    lightPalette.setColor(QPalette::HighlightedText, QColor("#ffffff"));
    lightPalette.setColor(QPalette::Link, QColor("#1d4ed8"));
    lightPalette.setColor(QPalette::Disabled, QPalette::WindowText, QColor("#7a8493"));
    lightPalette.setColor(QPalette::Disabled, QPalette::Text, QColor("#7a8493"));
    lightPalette.setColor(QPalette::Disabled, QPalette::ButtonText, QColor("#7a8493"));
    setPalette(lightPalette);

    QString css = UBFileSystemUtils::readTextFile(UBPlatformUtils::applicationEtcDirectory() + "/"+ qApp->applicationName()+".css");
    if (css.length() > 0)
        setStyleSheet(css);

    QApplication::setStartDragDistance(8); // default is 4, and is a bit small for tablets

    installEventFilter(this);

}


UBApplication::~UBApplication()
{
    UBPlatformUtils::destroy();

    UBFileSystemUtils::deleteAllTempDirCreatedDuringSession();

    delete mainWindow;
    mainWindow = 0;

    UBPersistenceManager::destroy();

    UBDownloadManager::destroy();

    UBDrawingController::destroy();

    UBSettings::destroy();

    UBCryptoUtils::destroy();

    UBToolsManager::destroy();

    if(mApplicationTranslator != NULL){
        delete mApplicationTranslator;
        mApplicationTranslator = NULL;
    }
    if(mQtGuiTranslator!=NULL){
        delete mQtGuiTranslator;
        mQtGuiTranslator = NULL;
    }

    delete staticMemoryCleaner;
    staticMemoryCleaner = 0;
}

QString UBApplication::checkLanguageAvailabilityForSankore(QString &language)
{
    QStringList availableTranslations = UBPlatformUtils::availableTranslations();

    if(availableTranslations.contains(language,Qt::CaseInsensitive))
        return language;
    else{
        if(language.length() > 2){
            QString shortLanguageCode = language.left(2);

            foreach (const QString &str, availableTranslations) {
                       if (str.contains(shortLanguageCode))
                           return shortLanguageCode;
                   }

        }
    }
    return QString("");
}

void UBApplication::setupTranslators(QStringList args)
{
    QString forcedLanguage("");
    if(args.contains("-lang"))
        forcedLanguage=args.at(args.indexOf("-lang") + 1);
// TODO claudio: this has been commented because some of the translation seem to be loaded at this time
//               especially tools name. This is a workaround and we have to be able to load settings without
//               impacting the translations
//    else{
//        QString setLanguage = UBSettings::settings()->appPreferredLanguage->get().toString();
//        if(!setLanguage.isEmpty())
//            forcedLanguage = setLanguage;
//    }

    QString language("");

    if(!forcedLanguage.isEmpty())
        language = checkLanguageAvailabilityForSankore(forcedLanguage);

    if(language.isEmpty()){
        QString systemLanguage = UBPlatformUtils::systemLanguage();
        language = checkLanguageAvailabilityForSankore(systemLanguage);
    }

    if(language.isEmpty()){
        language = "en_US";
        //fallback if no translation are available
    }
    else{
        mApplicationTranslator = new QTranslator(this);
        mQtGuiTranslator = new QTranslator(this);

        if (mApplicationTranslator->load(UBPlatformUtils::translationPath(QString("OpenBoard_"),language)))
            installTranslator(mApplicationTranslator);

        // Qt 6 keeps common widget translations (including QFileDialog) in
        // qtbase_*.qm.  Prefer the copy shipped with OpenBoard so installed
        // builds do not depend on a developer Qt installation being present.
        QString qtGuiTranslationPath = UBPlatformUtils::translationPath(
                "qtbase_", language);

        if(!QFile(qtGuiTranslationPath).exists())
        {
            qtGuiTranslationPath = UBPlatformUtils::translationPath(
                    "qtbase_", language.left(2));

            if(!QFile(qtGuiTranslationPath).exists())
            {
                qtGuiTranslationPath = "";
            }
        }

        QLocale locale(language);
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
        QString qtTranslationPath = QLibraryInfo::path(QLibraryInfo::TranslationsPath);
#else
        QString qtTranslationPath = QLibraryInfo::location(QLibraryInfo::TranslationsPath);
#endif
        bool loaded = false;

        if (qtGuiTranslationPath.isEmpty())
        {
            loaded = mQtGuiTranslator->load(
                    locale, "qtbase", "_", qtTranslationPath, ".qm");
            if (!loaded)
                loaded = mQtGuiTranslator->load(
                        locale, "qt", "_", qtTranslationPath, ".qm");
        }
        else
        {
            loaded = mQtGuiTranslator->load(qtGuiTranslationPath);
        }

        if (loaded)
        {
            qDebug() << "Loaded Qt Gui translations";
            installTranslator(mQtGuiTranslator);
        }
        else
        {
            qWarning() << "Qt gui translations in " << language << " are not available or could not be loaded";
        }

        // QtWebEngine translations
        QTranslator* qtWebEngineTranslator = new QTranslator(this);
        loaded = qtWebEngineTranslator->load(locale, "qtwebengine", "_", qtTranslationPath, ".qm");

        if (loaded)
        {
            qDebug() << "Loaded QtWebengine translations";
            installTranslator(qtWebEngineTranslator);
        }
        else
        {
            qWarning() << "QtWebEngine translations in " << language << " are not available or could not be loaded";
        }
    }

    QLocale::setDefault(QLocale(language));
    qDebug() << "Running application in:" << language;
}

int UBApplication::exec(const QString& pFileToImport)
{
    QPixmapCache::setCacheLimit(1024 * 100);

    displayManager = new UBDisplayManager(staticMemoryCleaner);

#ifdef Q_OS_WIN
    // Team Edition always starts with a real Windows frame. This must be set
    // before UBMainWindow is constructed; calling showNormal() later cannot
    // restore a title bar to a window created with FramelessWindowHint.
    UBSettings::settings()->appRunInWindow->set(true);
#endif

    if (UBSettings::settings()->appRunInWindow->get().toBool()) {
        mainWindow = new UBMainWindow(0,
                Qt::Window |
                Qt::WindowCloseButtonHint |
                Qt::WindowMinimizeButtonHint |
                Qt::WindowMaximizeButtonHint |
                Qt::WindowShadeButtonHint
        ); // deleted by application destructor
    } else {
        mainWindow = new UBMainWindow(0, Qt::FramelessWindowHint); // deleted by application destructor
    }

    mainWindow->setAttribute(Qt::WA_NativeWindow, true);

    mainWindow->actionCopy->setShortcuts(QKeySequence::Copy);
    mainWindow->actionPaste->setShortcuts(QKeySequence::Paste);
    mainWindow->actionCut->setShortcuts(QKeySequence::Cut);

    UBThumbnailUI::_private::initCatalog();

    connect(mainWindow->actionBoard, SIGNAL(triggered()), this, SLOT(showBoard()));
    connect(mainWindow->actionDocument, SIGNAL(triggered()), this, SLOT(showDocument()));
    connect(mainWindow->actionDocument, SIGNAL(triggered()), this, SLOT(stopScript()));
    connect(mainWindow->actionQuit, SIGNAL(triggered()), this, SLOT(closing()));
    connect(mainWindow, SIGNAL(closeEvent_Signal(QCloseEvent*)), this, SLOT(closeEvent(QCloseEvent*)));

    boardController = new UBBoardController(mainWindow);
    boardController->init();

    webController = new UBWebController(mainWindow);
    documentController = new UBDocumentController(mainWindow);

    UBDrawingController::drawingController()->setStylusTool((int)UBStylusTool::Pen);

    applicationController = new UBApplicationController(boardController->controlView(),
                                                        boardController->displayView(),
                                                        mainWindow,
                                                        staticMemoryCleaner,
                                                        boardController->paletteManager()->rightPalette());


    if (!UBApplication::fileToOpen.isEmpty())
    {
        if (!UBApplication::fileToOpen.endsWith("ubx"))
           applicationController->importFile(UBApplication::fileToOpen);
        else
            applicationController->showMessage(tr("Cannot open your UBX file directly. Please import it in Documents mode instead"), false);
    }

    connect(applicationController, SIGNAL(mainModeChanged(UBApplicationController::MainMode)),
            boardController->paletteManager(), SLOT(slot_changeMainMode(UBApplicationController::MainMode)));

    connect(applicationController, SIGNAL(desktopMode(bool)),
            boardController->paletteManager(), SLOT(slot_changeDesktopMode(bool)));

    connect(applicationController, SIGNAL(mainModeChanged(UBApplicationController::MainMode))
          , boardController,       SLOT(appMainModeChanged(UBApplicationController::MainMode)));

    // Desktop capture range is chosen before entering desktop mode.  Keeping
    // this menu on the main Desktop button avoids duplicating capture options
    // on the compact recording palette.
    QMenu *desktopCaptureMenu = new QMenu(mainWindow);
    UBPodcastController *podcastController = UBPodcastController::instance();
    setupSystemTray();
    const QList<QAction*> desktopCaptureActions =
            podcastController->desktopCaptureModeActions();
    foreach (QAction *captureAction, desktopCaptureActions)
    {
        desktopCaptureMenu->addAction(captureAction);
        connect(captureAction, &QAction::triggered, this,
                [this, podcastController, captureAction](bool) {
            podcastController->setDesktopCaptureMode(
                    static_cast<UBPodcastController::DesktopCaptureMode>(
                            captureAction->data().toInt()));
            applicationController->showDesktop(false);
            stopScript();

            // The desktop and recording palette need to be visible before an
            // area selector or application picker is displayed.  Prepare the
            // chosen range immediately after entering desktop mode so the
            // user knows what will be recorded before pressing Record.
            QTimer::singleShot(0, this, [this, podcastController]() {
                if (!podcastController->prepareDesktopCapture())
                    showBoard();
            });
        });
    }

#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
    foreach (QObject *desktopWidget, mainWindow->actionDesktop->associatedObjects())
#else
    foreach (QWidget *desktopWidget, mainWindow->actionDesktop->associatedWidgets())
#endif
    {
        if (QToolButton *desktopButton = qobject_cast<QToolButton*>(desktopWidget))
        {
            desktopButton->setObjectName("ubButtonMenu");
            desktopButton->setPopupMode(QToolButton::InstantPopup);
            desktopButton->setMenu(desktopCaptureMenu);
        }
    }
#if defined(Q_OS_OSX) || defined(Q_OS_LINUX)
    connect(mainWindow->actionHideApplication, SIGNAL(triggered()), this, SLOT(showMinimized()));
#else
    connect(mainWindow->actionHideApplication, SIGNAL(triggered()), mainWindow, SLOT(showMinimized()));
#endif

    mPreferencesController = new UBPreferencesController(mainWindow);

    connect(mainWindow->actionPreferences, SIGNAL(triggered()), mPreferencesController, SLOT(show()));
    connect(mainWindow->actionCheckUpdate, SIGNAL(triggered()), applicationController, SLOT(checkUpdateRequest()));


    toolBarPositionChanged(UBSettings::settings()->appToolBarPositionedAtTop->get());

    bool bUseMultiScreen = UBSettings::settings()->appUseMultiscreen->get().toBool();
    mainWindow->actionMultiScreen->setChecked(bUseMultiScreen);
    connect(mainWindow->actionMultiScreen, SIGNAL(triggered(bool)), applicationController, SLOT(useMultiScreen(bool)));
    connect(mainWindow->actionWidePageSize, SIGNAL(triggered(bool)), boardController, SLOT(setWidePageSize(bool)));
    connect(mainWindow->actionRegularPageSize, SIGNAL(triggered(bool)), boardController, SLOT(setRegularPageSize(bool)));

    connect(mainWindow->actionCut, SIGNAL(triggered()), applicationController, SLOT(actionCut()));
    connect(mainWindow->actionCopy, SIGNAL(triggered()), applicationController, SLOT(actionCopy()));
    connect(mainWindow->actionPaste, SIGNAL(triggered()), applicationController, SLOT(actionPaste()));

    applicationController->initScreenLayout(bUseMultiScreen);
    boardController->setupLayout();

    if (pFileToImport.length() > 0)
    {
        if (!pFileToImport.endsWith("ubx"))
            applicationController->importFile(pFileToImport);
        else
            applicationController->showMessage(tr("Cannot open your UBX file directly. Please import it in Documents mode instead"), false);
    }

    if (UBSettings::settings()->appStartupBehavior->get().toInt()
            == UBSettings::ShowDocumentHistory)
        applicationController->showDocument();
    else
        applicationController->showBoard();

    // Each newly installed version gets one release-notes presentation even
    // when recurring startup hints are disabled. The palette records only a
    // version it actually displayed, without changing that user preference.
    UBApplication::boardController->paletteManager()->tipsPalette()->showAtStartup();

    emit UBDrawingController::drawingController()->colorPaletteChanged();

    onScreenCountChanged(displayManager->numScreens());
    connect(displayManager, SIGNAL(availableScreenCountChanged(int)), this, SLOT(onScreenCountChanged(int)));
    return QApplication::exec();
}

void UBApplication::onScreenCountChanged(int newCount)
{
    mainWindow->actionMultiScreen->setEnabled(newCount > 1);
}

void UBApplication::showMinimized()
{
#ifdef Q_OS_OSX
    mainWindow->hide();
    bIsMinimized = true;
#elif defined(Q_OS_LINUX)
    mainWindow->showMinimized();
    bIsMinimized = true;
#endif

}


void UBApplication::startScript()
{
    this->boardController->freezeW3CWidgets(false);
}

void UBApplication::stopScript()
{
    this->boardController->freezeW3CWidgets(true);
}

void UBApplication::showBoard()
{
    applicationController->showBoard();
}

void UBApplication::showInternet()
{
    applicationController->showInternet();
    webController->showTabAtTop(true);
}

void UBApplication::showDocument()
{
    applicationController->showDocument();
}

int UBApplication::toolBarHeight()
{
    return mainWindow->boardToolBar->rect().height();
}


void UBApplication::toolBarPositionChanged(QVariant topOrBottom)
{
    Qt::ToolBarArea area;

    if (topOrBottom.toBool())
        area = Qt::TopToolBarArea;
    else
        area = Qt::BottomToolBarArea;

    mainWindow->addToolBar(area, mainWindow->boardToolBar);
    mainWindow->addToolBar(area, mainWindow->documentToolBar);

    webController->showTabAtTop(topOrBottom.toBool());

}


void UBApplication::toolBarDisplayTextChanged(QVariant display)
{
    Qt::ToolButtonStyle toolButtonStyle = display.toBool() ? Qt::ToolButtonTextUnderIcon : Qt::ToolButtonIconOnly;
    mainWindow->boardToolBar->setToolButtonStyle(toolButtonStyle);
    mainWindow->webToolBar->setToolButtonStyle(toolButtonStyle);
    mainWindow->documentToolBar->setToolButtonStyle(toolButtonStyle);
}


void UBApplication::closeEvent(QCloseEvent *event)
{
    // Let the shared exit path save first, then close all windows together.
    // The system tray is an optional entrance, not a destination for Close.
    event->ignore();
    closing();
}

void UBApplication::setupSystemTray()
{
#ifdef Q_OS_WIN
    if (mSystemTray)
        return;
    mSystemTray = new QSystemTrayIcon(windowIcon(), this);
    mSystemTray->setObjectName("ubSystemTray");
    mSystemTray->setToolTip(tr("OpenBoard — 双击打开"));
    auto* menu = new QMenu(mainWindow);
    menu->setObjectName("ubSystemTrayMenu");
    auto* open = menu->addAction(tr("打开 OpenBoard"));
    open->setObjectName("ubTrayOpen");
    connect(open, &QAction::triggered, this, &UBApplication::restoreFromTray);
    menu->addSeparator();
    auto* exit = menu->addAction(tr("退出"));
    exit->setObjectName("ubTrayExit");
    connect(exit, &QAction::triggered, this, &UBApplication::closing);
    connect(UBPodcastController::instance(), &UBPodcastController::recordingStateChanged,
            exit, [exit](UBPodcastController::RecordingState state) {
        const bool stopped = state == UBPodcastController::Stopped;
        exit->setEnabled(stopped);
        exit->setText(stopped ? tr("退出") : tr("退出（请先结束录制）"));
    });
    mSystemTray->setContextMenu(menu);
    connect(mSystemTray, &QSystemTrayIcon::activated, this,
            [this](QSystemTrayIcon::ActivationReason reason) {
        if (reason == QSystemTrayIcon::DoubleClick)
            restoreFromTray();
    });
    // Qt re-registers this icon if Explorer/the notification area restarts.
    mSystemTray->show();
    connect(this, &QCoreApplication::aboutToQuit, mSystemTray, &QSystemTrayIcon::hide);
#endif
}

void UBApplication::restoreFromTray()
{
    if (isClosing || !mainWindow || !applicationController)
        return;
    if (QWidget* modal = activeModalWidget())
    {
        modal->raise();
        modal->activateWindow();
        return;
    }
    if (applicationController->isShowingDesktop())
        applicationController->showBoard();
    else
    {
        // Preserve the selected document/page, history view and maximization.
        mainWindow->setWindowState(mainWindow->windowState() & ~Qt::WindowMinimized);
        mainWindow->show();
    }
    mainWindow->raise();
    mainWindow->activateWindow();
    if (boardController && boardController->activeScene())
        boardController->activeScene()->refreshContentViews();
}

void UBApplication::closing()
{
    if (isClosing)
        return;
#ifdef Q_OS_WIN
    if (QWidget *modal = activeModalWidget())
    {
        modal->raise();
        modal->activateWindow();
        return;
    }
    // Check the recorder itself, not a tray item's enabled state. This also
    // protects the recording if the notification area is unavailable.
    const auto recordingState = UBPodcastController::instance()->recordingState();
    if (recordingState != UBPodcastController::Stopped)
    {
        showMessage(recordingState == UBPodcastController::Stopping
                ? tr("请完成视频处理和保存，再退出 OpenBoard。")
                : tr("请先结束录制，再退出 OpenBoard。"));
        return;
    }
#endif
    isClosing = true;
    if (mSystemTray)
        mSystemTray->hide();

    if (UBSettings::settings()->emptyTrashForOlderDocuments->get().toBool())
    {
        UBDocumentTreeModel *docModel = UBPersistenceManager::persistenceManager()->mDocumentTreeStructureModel;
        documentController->deleteDocumentsInFolderOlderThan(docModel->trashIndex(), UBSettings::settings()->emptyTrashDaysValue->get().toInt());
        if (docModel->hasChildren(docModel->trashIndex()))
            documentController->deleteEmptyFolders(docModel->trashIndex());
    }

    if (boardController)
        boardController->closing();

    if (applicationController)
        applicationController->closing();

    if (webController)
        webController->closing();

    UBSettings::settings()->closing();

    UBSettings::settings()->appToolBarPositionedAtTop->set(mainWindow->toolBarArea(mainWindow->boardToolBar) == Qt::TopToolBarArea);

    // A native close event can be the caller. Let it unwind before Qt
    // dispatches the final close events for every top-level window.
    QTimer::singleShot(0, this, [] { QCoreApplication::quit(); });
}


void UBApplication::showMessage(const QString& message, bool showSpinningWheel)
{
    if (applicationController)
        applicationController->showMessage(message, showSpinningWheel);
}


void UBApplication::setDisabled(bool disable)
{
    boardController->setDisabled(disable);
}


void UBApplication::decorateActionMenu(QAction* action)
{
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
    foreach(QObject* menuWidget,  action->associatedObjects())
#else
    foreach(QWidget* menuWidget,  action->associatedWidgets())
#endif
    {
        QToolButton *tb = qobject_cast<QToolButton*>(menuWidget);

        if (tb && !tb->menu())
        {
            tb->setObjectName("ubButtonMenu");
            tb->setPopupMode(QToolButton::InstantPopup);
            QMenu* menu = new QMenu(mainWindow);

            QActionGroup* pageSizeGroup = new QActionGroup(mainWindow);
            QAction* borderlessPage = mainWindow->findChild<QAction*>("actionBorderlessPageSize");
            if (!borderlessPage)
            {
                borderlessPage = new QAction(QStringLiteral("无边全屏白布"), mainWindow);
                borderlessPage->setObjectName("actionBorderlessPageSize");
                borderlessPage->setCheckable(true);
                connect(borderlessPage, &QAction::triggered, boardController, &UBBoardController::setBorderlessPageSize);
            }
            pageSizeGroup->addAction(mainWindow->actionWidePageSize);
            pageSizeGroup->addAction(mainWindow->actionRegularPageSize);
            pageSizeGroup->addAction(mainWindow->actionCustomPageSize);
            pageSizeGroup->addAction(borderlessPage);

            QMenu* documentSizeMenu = menu->addMenu(QIcon(":/images/toolbar/pageSize.png"),tr("Page Size"));
            documentSizeMenu->addAction(mainWindow->actionWidePageSize);
            documentSizeMenu->addAction(mainWindow->actionRegularPageSize);
            documentSizeMenu->addAction(borderlessPage);
            documentSizeMenu->addAction(mainWindow->actionCustomPageSize);
            menu->addAction(mainWindow->actionCut);
            menu->addAction(mainWindow->actionCopy);
            menu->addAction(mainWindow->actionPaste);
            menu->addAction(mainWindow->actionHideApplication);
            menu->addAction(mainWindow->actionSleep);

            menu->addSeparator();
            menu->addAction(mainWindow->actionHintsAndTips);
            QAction* workbenchLink = menu->addAction(mainWindow->actionTeachingWorkbench->icon(),
                    QStringLiteral("教学培训工作台"));
            workbenchLink->setToolTip(mainWindow->actionTeachingWorkbench->toolTip());
            connect(workbenchLink, &QAction::triggered, mainWindow, [] {
                mainWindow->actionTeachingWorkbench->trigger();
            });
            menu->addSeparator();
            menu->addAction(mainWindow->actionPreferences);
            menu->addAction(mainWindow->actionBackgrounds);

            QAction* snapAction = mainWindow->actionSnap;
            if (!snapAction->property("ubSnapMenuBaseText").isValid())
                snapAction->setProperty("ubSnapMenuBaseText", snapAction->text());

            const QString snapBaseText =
                    snapAction->property("ubSnapMenuBaseText").toString();
            const auto updateSnapMenuText = [snapAction, snapBaseText](bool checked) {
                snapAction->setText(checked
                        ? snapBaseText + QStringLiteral("  ") + QChar(0x2713)
                        : snapBaseText);
            };
            connect(snapAction, &QAction::toggled, menu, updateSnapMenuText);
            updateSnapMenuText(snapAction->isChecked());
            menu->addAction(snapAction);

            QMenu* startupSettingsMenu = menu->addMenu(
                    QIcon(":/images/toolbar/settings.png"), tr("Startup Settings"));
            QActionGroup* startupBehaviorGroup = new QActionGroup(startupSettingsMenu);
            startupBehaviorGroup->setExclusive(true);

            const int startupBehavior = UBSettings::settings()->appStartupBehavior->get().toInt();
            const QList<QPair<QString, int> > startupBehaviorOptions = {
                qMakePair(tr("Restore the last whiteboard"),
                          static_cast<int>(UBSettings::RestoreLastDocument)),
                qMakePair(tr("Create a new whiteboard"),
                          static_cast<int>(UBSettings::CreateNewDocument)),
                qMakePair(tr("Show document history"),
                          static_cast<int>(UBSettings::ShowDocumentHistory))
            };

            for (const QPair<QString, int>& option : startupBehaviorOptions)
            {
                QAction* startupAction = startupSettingsMenu->addAction(option.first);
                startupAction->setCheckable(true);
                startupAction->setData(option.second);
                startupAction->setChecked(option.second == startupBehavior);
                startupBehaviorGroup->addAction(startupAction);
            }

            connect(startupBehaviorGroup, &QActionGroup::triggered, this,
                    [](QAction* selectedAction) {
                if (selectedAction)
                    UBSettings::settings()->appStartupBehavior->setInt(
                            selectedAction->data().toInt());
            });

            menu->addAction(mainWindow->actionMultiScreen);
            if (!UBSettings::settings()->appHideCheckForSoftwareUpdate->get().toBool())
                menu->addAction(mainWindow->actionCheckUpdate);
            menu->addSeparator();
            menu->addAction(mainWindow->actionQuit);

            tb->setMenu(menu);
        }
    }
}


void UBApplication::updateProtoActionsState()
{
    if (mainWindow)
    {
        mainWindow->actionMultiScreen->setVisible(true);
    }

    foreach(QMenu* protoMenu, mProtoMenus)
        protoMenu->setVisible(true);

}


void UBApplication::insertSpaceToToolbarBeforeAction(QToolBar* toolbar, QAction* action, int width)
{
    QWidget* spacer = new QWidget();

    if (width >= 0){
        QHBoxLayout *layout = new QHBoxLayout();
        layout->addSpacing(width);
        spacer->setLayout(layout);
    }
    else
        spacer->setSizePolicy(QSizePolicy::MinimumExpanding, QSizePolicy::Preferred);

    toolbar->insertWidget(action, spacer);
}


bool UBApplication::eventFilter(QObject *obj, QEvent *event)
{
    bool result = QObject::eventFilter(obj, event);

    if (event->type() == QEvent::FileOpen)
    {
        QFileOpenEvent *fileToOpenEvent = static_cast<QFileOpenEvent *>(event);

        UBPlatformUtils::setFrontProcess();

        if (applicationController)
        {
            if (!fileToOpenEvent->file().endsWith("ubx"))
                applicationController->importFile(fileToOpenEvent->file());
            else
                applicationController->showMessage(tr("Cannot open your UBX file directly. Please import it in Documents mode instead"), false);
        }
        else
        {
            //startup : progressdialog.exec() is called and fileOpenEvent is consumed too early
            // we store the file and will import it when the documents tree is ready

            UBApplication::fileToOpen = fileToOpenEvent->file();
            return true;
        }
    }

    else if (event->type() == QEvent::TabletEnterProximity)
    {
        // Proximity alone must not take control away from a physical mouse.
        // It is safe to initialise stylus ownership when no pointing device
        // has been observed yet; later presses or actual canvas hover provide
        // the hand-off from mouse to stylus (never a tool-mode change).
        if (boardController && boardController->controlView()
                && boardController->controlView()->isVisible()
                && mPointerInputDevice == PointerInputDevice::Unknown)
        {
            mPointerInputDevice = PointerInputDevice::Stylus;
            setTabletCursorOverride(true);
        }
    }

    else if (event->type() == QEvent::TabletLeaveProximity)
    {
        if (boardController && boardController->controlView())
            boardController->controlView()->forcedTabletRelease();

        if (mPointerInputDevice == PointerInputDevice::Stylus)
        {
            setTabletCursorOverride(false);
            mPointerInputDevice = PointerInputDevice::Unknown;
        }
    }

    else if (event->type() == QEvent::TabletPress)
    {
        QTabletEvent *tabletEvent = static_cast<QTabletEvent *>(event);
#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
        const bool eraserTip = tabletEvent->pointerType()
                == QPointingDevice::PointerType::Eraser;
#else
        const bool eraserTip = tabletEvent->pointerType()
                == QTabletEvent::Eraser;
#endif
        mPointerInputDevice = PointerInputDevice::Stylus;
        if (!eraserTip)
            activateStylusInput();
        else
            setTabletCursorOverride(true);
    }

    else if (event->type() == QEvent::TabletMove)
    {
        if (!boardController || !boardController->controlView() || !mainWindow)
            return result;

        auto* tabletEvent = static_cast<QTabletEvent*>(event);
        auto* target = qobject_cast<QWidget*>(obj);
        auto* view = qobject_cast<UBBoardView*>(target);
        if (!view && target)
            view = qobject_cast<UBBoardView*>(target->parentWidget());
        const int tool = UBDrawingController::drawingController()->stylusTool();
        const bool toolOwnsCursor = UBDrawingController::drawingController()->isDrawingTool(tool)
                || tool == UBStylusTool::Eraser || tool == UBStylusTool::Capture
                || tool == UBStylusTool::Pointer;
        const bool canvasHover = view && (target == view || target == view->viewport())
                && view->isVisible() && view->isInteractive()
                && tabletEvent->buttons() == Qt::NoButton
                && QApplication::mouseButtons() == Qt::NoButton
                && view->viewport()->cursor().shape() != Qt::ClosedHandCursor;
        const QCursor* activeOverride = QApplication::overrideCursor();
        const bool foreignOverride = activeOverride && (!mTabletCursorOverrideActive
                || activeOverride->shape() == Qt::WaitCursor || activeOverride->shape() == Qt::BusyCursor);
        if (!foreignOverride)
        {
            // Windows can label the enter event as a mouse even when the next
            // input is a hovering pen. Real tablet motion over the canvas is
            // sufficient to restore cursor ownership; no press/tool switch is
            // needed. Controls and selection handles retain their own cursors.
            if (canvasHover && toolOwnsCursor && !QApplication::activePopupWidget()
                    && !QApplication::activeModalWidget())
            {
                view->setToolCursor(tool);
                activateStylusInput();
            }
            else if (mPointerInputDevice == PointerInputDevice::Stylus)
            {
                updateTabletCursorOverride(tool);
            }
        }
    }

#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
    else if (event->type() == QEvent::Enter)
    {
        // QEnterEvent has no MouseEventSource. Its pointing device is still
        // sufficient for cursor ownership. Neither entry nor pointer motion
        // changes the manually selected tool.
        QEnterEvent *enterEvent = static_cast<QEnterEvent *>(event);
        const QInputDevice *device = enterEvent->pointingDevice();
        if (device && (device->type() == QInputDevice::DeviceType::Mouse
                       || device->type() == QInputDevice::DeviceType::TouchPad))
        {
            mPointerInputDevice = PointerInputDevice::Mouse;
            setTabletCursorOverride(false);
        }
    }
#endif

    else if (event->type() == QEvent::MouseMove
            || event->type() == QEvent::MouseButtonPress
            || event->type() == QEvent::MouseButtonRelease)
    {
        QMouseEvent *mouseEvent = static_cast<QMouseEvent *>(event);
        if (isGenuineMouseEvent(mouseEvent))
            activateMouseInput();
    }


    else if (event->type() == QEvent::ApplicationActivate)
    {
        boardController->controlView()->setMultiselection(false);

#if defined(Q_OS_OSX)
        if (bIsMinimized) {
            if (mainWindow->isHidden())
                mainWindow->show();
            bIsMinimized = false;
        }
#elif defined(Q_OS_LINUX)
        if (bIsMinimized) {
            bIsMinimized = false;
            UBPlatformUtils::showFullScreen(mainWindow);
        }
#endif
    }

    else if (event->type() == QEvent::KeyRelease)
    {
        // intercept key release events for shortcut handler
        QKeyEvent *keyEvent = static_cast<QKeyEvent *>(event);

        return UBShortcutManager::shortcutManager()->handleKeyReleaseEvent(keyEvent)
                    || result;
    }

    return result;
}

bool UBApplication::isGenuineMouseEvent(const QMouseEvent *event) const
{
    if (!event || event->source() != Qt::MouseEventNotSynthesized)
        return false;

#if (QT_VERSION >= QT_VERSION_CHECK(6, 0, 0))
    const QInputDevice *device = event->pointingDevice();
    return device && (device->type() == QInputDevice::DeviceType::Mouse
            || device->type() == QInputDevice::DeviceType::TouchPad);
#else
    return true;
#endif
}

void UBApplication::activateMouseInput()
{
    mPointerInputDevice = PointerInputDevice::Mouse;

    // Removing the application override is what allows the toolbar,
    // recording palette, capture control and page strip to expose their own
    // cursors. The board viewport already owns the current tool cursor.
    setTabletCursorOverride(false);
}

void UBApplication::activateStylusInput()
{
    mPointerInputDevice = PointerInputDevice::Stylus;
    setTabletCursorOverride(true);
}

void UBApplication::setTabletCursorOverride(bool enabled)
{
    if (enabled)
    {
        if (!boardController || !boardController->controlView())
            return;

        const int tool = UBDrawingController::drawingController()->stylusTool();
        const QCursor cursor = UBResources::resources()->cursorForTool(tool);
        if (mTabletCursorOverrideActive && QApplication::overrideCursor())
            QApplication::changeOverrideCursor(cursor);
        else
        {
            QApplication::setOverrideCursor(cursor);
            mTabletCursorOverrideActive = true;
        }
    }
    else if (mTabletCursorOverrideActive)
    {
        QApplication::restoreOverrideCursor();
        mTabletCursorOverrideActive = false;
    }
}

void UBApplication::updateTabletCursorOverride(int tool)
{
    if (!mTabletCursorOverrideActive)
        return;

    const QCursor cursor = UBResources::resources()->cursorForTool(tool);
    if (QApplication::overrideCursor())
        QApplication::changeOverrideCursor(cursor);
    else
        QApplication::setOverrideCursor(cursor);
}


void UBApplication::handleOpenMessage(quint32 instanceId, QByteArray message)
{
    Q_UNUSED(instanceId)

    QString filename = QString::fromUtf8(message);
    qDebug() << "received message" << filename;

    if (filename == UBSettings::appPingMessage)
    {
        qDebug() << "received ping";
        return;
    }

    qDebug() << "importing file" << filename;

    UBApplication::applicationController->importFile(filename);

    return;
}

void UBApplication::cleanup()
{
    if (applicationController) delete applicationController;
    if (boardController) delete boardController;
    if (webController) delete webController;
    if (documentController) delete documentController;

    applicationController = NULL;
    boardController = NULL;
    webController = NULL;
    documentController = NULL;
}

QString UBApplication::urlFromHtml(QString html)
{
    QString _html;
    static const QRegularExpression comments("\\<![ \r\n\t]*(--([^\\-]|[\r\n]|-[^\\-])*--[ \r\n\t]*)\\>");
    QString url;
    QDomDocument domDoc;

    //    We remove all the comments & CRLF of this html
    _html = html.remove(comments);
    domDoc.setContent(_html.remove(QChar('\0')));
    QDomElement rootElem = domDoc.documentElement();

    //  QUICKFIX: Here we have to check rootElem. Sometimes it can be a <meta> tag
    //  In such a case we will not be able to retrieve the src value
    if(rootElem.tagName().toLower().contains("meta")){
        qDebug() << rootElem.firstChildElement().tagName();
        //  In that case we get the next element
        url = rootElem.firstChildElement().attribute("src");
    }else{
        url = rootElem.attribute("src");
    }

    return url;
}

bool UBApplication::isFromWeb(QString url)
{
    bool res = true;

    if( url.startsWith("openboardtool://") ||
        url.startsWith("file://") ||
        url.startsWith("/")){
        res = false;
    }

    return res;
}
