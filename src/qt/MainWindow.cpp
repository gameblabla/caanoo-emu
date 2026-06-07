#include "MainWindow.h"
#include "ControlConfigDialog.h"
#include "SettingsDialog.h"

#include <QAction>
#include <QApplication>
#include <QDir>
#include <QDockWidget>
#include <QFileDialog>
#include <QFileInfo>
#include <QIcon>
#include <QKeySequence>
#include <QLabel>
#include <QListView>
#include <QMenuBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QSettings>
#include <QSocketNotifier>
#include <QStandardItemModel>
#include <QStatusBar>
#include <QTextCursor>
#include <QToolBar>

#include <csignal>
#include <unistd.h>

namespace {
// Self-pipe used to forward POSIX SIGINT/SIGTERM into the Qt event loop, which is
// the only safe place to touch Qt objects.
int g_signalPipe[2] = {-1, -1};
constexpr int kGpeRole = Qt::UserRole + 1;
}

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent) {
    setWindowTitle(QStringLiteral("GPH Caanoo/WIZ"));
    setWindowIcon(QIcon(QStringLiteral(":/icons/caanoo.png")));
    loadSettings();
    loadControlSettings();
    createMenusAndToolbar();
    buildCentralUi();
    resize(960, 720);

    connect(&m_core, &EmulatorCore::outputReady, this, &MainWindow::appendOutput);
    connect(&m_core, &EmulatorCore::started, this, &MainWindow::emulatorStarted);
    connect(&m_core, &EmulatorCore::finished, this, &MainWindow::emulatorFinished);
    connect(&m_core, &EmulatorCore::launchFailed, this, &MainWindow::emulatorFailed);
    connect(&m_core, &EmulatorCore::statusChanged, m_status, &QLabel::setText);

    setupSignalHandling();

    if (!m_libraryFolder.isEmpty() && QFileInfo::exists(m_libraryFolder))
        loadLibrary(m_libraryFolder);
    updateActions();
}

// ---- POSIX signal handling -------------------------------------------------

void MainWindow::posixSignalHandler(int) {
    if (g_signalPipe[1] != -1) {
        const char byte = 1;
        ssize_t n = ::write(g_signalPipe[1], &byte, 1);
        (void)n;
    }
}

void MainWindow::setupSignalHandling() {
    if (::pipe(g_signalPipe) != 0) return;
    m_signalNotifier = new QSocketNotifier(g_signalPipe[0], QSocketNotifier::Read, this);
    connect(m_signalNotifier, &QSocketNotifier::activated, this, &MainWindow::onPosixSignal);
    std::signal(SIGINT, &MainWindow::posixSignalHandler);
    std::signal(SIGTERM, &MainWindow::posixSignalHandler);
}

void MainWindow::onPosixSignal() {
    char buf[16];
    while (::read(g_signalPipe[0], buf, sizeof(buf)) > 0) { /* drain */ }
    if (m_core.isRunning()) {
        appendOutput(QStringLiteral("Interrupt received; stopping the running game.\n"));
        m_core.killNow();
    } else {
        qApp->quit();
    }
}

// ---- UI construction -------------------------------------------------------

void MainWindow::createMenusAndToolbar() {
    QMenu *file = menuBar()->addMenu(QStringLiteral("File"));
    QAction *openFolder = file->addAction(QStringLiteral("Open Game Folder..."));
    openFolder->setShortcut(QKeySequence::Open);
    connect(openFolder, &QAction::triggered, this, &MainWindow::browseFolder);
    QAction *openGpe = file->addAction(QStringLiteral("Open Single GPE..."));
    connect(openGpe, &QAction::triggered, this, &MainWindow::openSingleGpe);
    file->addSeparator();
    QAction *quit = file->addAction(QStringLiteral("Quit"));
    quit->setShortcut(QKeySequence::Quit);
    connect(quit, &QAction::triggered, this, &QWidget::close);

    QMenu *emu = menuBar()->addMenu(QStringLiteral("Emulation"));
    m_runAct = emu->addAction(QStringLiteral("Run"));
    m_runAct->setShortcut(Qt::Key_F5);
    connect(m_runAct, &QAction::triggered, this, &MainWindow::launchSelected);
    m_stopAct = emu->addAction(QStringLiteral("Stop"));
    connect(m_stopAct, &QAction::triggered, this, &MainWindow::stopEmulator);
    m_killAct = emu->addAction(QStringLiteral("Force Stop"));
    m_killAct->setShortcut(Qt::SHIFT | Qt::Key_F5);
    connect(m_killAct, &QAction::triggered, this, &MainWindow::forceKill);
    emu->addSeparator();
    QAction *settings = emu->addAction(QStringLiteral("Settings..."));
    connect(settings, &QAction::triggered, this, &MainWindow::openSettings);
    QAction *controls = emu->addAction(QStringLiteral("Configure Controls..."));
    controls->setShortcut(Qt::CTRL | Qt::Key_I);
    connect(controls, &QAction::triggered, this, &MainWindow::configureControls);

    QMenu *view = menuBar()->addMenu(QStringLiteral("View"));
    QAction *showLog = view->addAction(QStringLiteral("Show Log"));
    showLog->setCheckable(true);
    connect(showLog, &QAction::toggled, this, &MainWindow::toggleLog);
    QAction *clear = view->addAction(QStringLiteral("Clear Log"));
    connect(clear, &QAction::triggered, this, &MainWindow::clearOutput);

    QMenu *help = menuBar()->addMenu(QStringLiteral("Help"));
    QAction *about = help->addAction(QStringLiteral("About"));
    connect(about, &QAction::triggered, this, &MainWindow::showAbout);

    QToolBar *bar = addToolBar(QStringLiteral("Main"));
    bar->setMovable(false);
    bar->addAction(openFolder);
    bar->addSeparator();
    bar->addAction(m_runAct);
    bar->addAction(m_stopAct);
    bar->addSeparator();
    bar->addAction(settings);
    bar->addAction(controls);
}

void MainWindow::buildCentralUi() {
    m_model = new QStandardItemModel(this);
    m_view = new QListView(this);
    m_view->setModel(m_model);
    m_view->setViewMode(QListView::IconMode);
    m_view->setIconSize(QSize(96, 96));
    m_view->setGridSize(QSize(150, 150));
    m_view->setResizeMode(QListView::Adjust);
    m_view->setMovement(QListView::Static);
    m_view->setUniformItemSizes(true);
    m_view->setWordWrap(true);
    m_view->setSelectionMode(QAbstractItemView::SingleSelection);
    m_view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_view->setSpacing(8);
    connect(m_view, &QListView::doubleClicked, this, &MainWindow::itemActivated);
    connect(m_view, &QListView::activated, this, &MainWindow::itemActivated);
    setCentralWidget(m_view);

    m_output = new QPlainTextEdit(this);
    m_output->setReadOnly(true);
    m_output->setMaximumBlockCount(2000);
    m_output->setLineWrapMode(QPlainTextEdit::NoWrap);
    m_logDock = new QDockWidget(QStringLiteral("Log"), this);
    m_logDock->setWidget(m_output);
    m_logDock->setObjectName(QStringLiteral("logDock"));
    addDockWidget(Qt::BottomDockWidgetArea, m_logDock);
    m_logDock->hide();

    m_status = new QLabel(QStringLiteral("Ready"), this);
    statusBar()->addWidget(m_status, 1);
}

// ---- Library scanning ------------------------------------------------------

void MainWindow::setLibraryFolder(const QString &folder) {
    m_libraryFolder = folder;
    saveSettings();
    loadLibrary(folder);
    updateActions();
}

void MainWindow::loadLibrary(const QString &folder) {
    m_model->clear();
    const QIcon fallback(QStringLiteral(":/icons/caanoo.png"));
    QDir root(folder);
    if (!root.exists()) {
        m_status->setText(QStringLiteral("Folder not found: %1").arg(folder));
        return;
    }

    int count = 0;
    const QStringList subs = root.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString &sub : subs) {
        QDir gdir(root.filePath(sub));
        const QStringList gpes = gdir.entryList(QStringList() << QStringLiteral("*.gpe"), QDir::Files, QDir::Name);
        if (gpes.isEmpty()) continue;
        const QString gpePath = gdir.filePath(gpes.first());
        const QString base = QFileInfo(gpes.first()).completeBaseName();

        QString iconPath;
        if (gdir.exists(base + QStringLiteral(".png"))) {
            iconPath = gdir.filePath(base + QStringLiteral(".png"));
        } else {
            const QStringList pngs = gdir.entryList(QStringList() << QStringLiteral("*.png"), QDir::Files, QDir::Name);
            if (!pngs.isEmpty()) iconPath = gdir.filePath(pngs.first());
        }

        QStandardItem *item = new QStandardItem();
        item->setText(sub);
        item->setIcon(iconPath.isEmpty() ? fallback : QIcon(iconPath));
        item->setData(gpePath, kGpeRole);
        item->setToolTip(gpePath);
        item->setTextAlignment(Qt::AlignHCenter | Qt::AlignTop);
        m_model->appendRow(item);
        ++count;
    }

    if (count == 0)
        m_status->setText(QStringLiteral("No games found under %1 (expected one .gpe per subfolder)").arg(folder));
    else
        m_status->setText(QStringLiteral("%1 game(s) in %2").arg(count).arg(folder));
}

QString MainWindow::selectedGpe() const {
    if (!m_view || !m_view->selectionModel()) return QString();
    const QModelIndex idx = m_view->selectionModel()->currentIndex();
    if (!idx.isValid()) return QString();
    return idx.data(kGpeRole).toString();
}

// ---- Launching -------------------------------------------------------------

void MainWindow::setGamePath(const QString &path) { m_pendingGpe = path; }

void MainWindow::itemActivated(const QModelIndex &index) {
    if (!index.isValid()) return;
    const QString gpe = index.data(kGpeRole).toString();
    if (!gpe.isEmpty()) launchGpe(gpe);
}

void MainWindow::launchSelected() {
    if (m_core.isRunning()) return;
    QString gpe = selectedGpe();
    if (gpe.isEmpty()) gpe = m_pendingGpe;
    if (gpe.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("No game selected"),
                                 QStringLiteral("Select a game in the gallery, or use File > Open Single GPE."));
        return;
    }
    launchGpe(gpe);
}

void MainWindow::launchGpe(const QString &gpePath) {
    if (m_core.isRunning()) return;
    m_options.keyboardMap = m_keyboardMap;
    m_options.gamepadMap = m_gamepadMap;
    m_options.gpePath = gpePath;
    appendOutput(QStringLiteral("Starting %1\n").arg(gpePath));
    m_core.start(m_options);
}

void MainWindow::stopEmulator() {
    if (m_core.isRunning()) m_core.stop();
}

void MainWindow::forceKill() {
    if (m_core.isRunning()) m_core.killNow();
}

// ---- Menus / dialogs -------------------------------------------------------

void MainWindow::browseFolder() {
    const QString start = m_libraryFolder.isEmpty() ? QDir::homePath() : m_libraryFolder;
    const QString folder = QFileDialog::getExistingDirectory(this, QStringLiteral("Select games folder"), start);
    if (!folder.isEmpty()) setLibraryFolder(folder);
}

void MainWindow::openSingleGpe() {
    const QString file = QFileDialog::getOpenFileName(this, QStringLiteral("Open Caanoo/WIZ GPE"), QString(),
                                                      QStringLiteral("Caanoo/WIZ executables (*.gpe);;All files (*)"));
    if (!file.isEmpty()) launchGpe(file);
}

void MainWindow::openSettings() {
    SettingsDialog dlg(m_options, this);
    if (dlg.exec() != QDialog::Accepted) return;
    m_options = dlg.options();
    saveSettings();
}

void MainWindow::configureControls() {
    ControlConfigDialog dlg(m_keyboardMap, m_gamepadMap, this);
    if (dlg.exec() != QDialog::Accepted) return;
    m_keyboardMap = dlg.keyboardMap();
    m_gamepadMap = dlg.gamepadMap();
    saveControlSettings();
    statusBar()->showMessage(QStringLiteral("Control mapping saved"), 3000);
}

void MainWindow::toggleLog(bool visible) {
    if (m_logDock) m_logDock->setVisible(visible);
}

void MainWindow::clearOutput() { if (m_output) m_output->clear(); }

void MainWindow::showAbout() {
    QMessageBox::about(this, QStringLiteral("About GPH Caanoo/WIZ"),
                       QStringLiteral("GPH Caanoo/WIZ emulator.\n\n"
                                      "A Qt6 front end for the Caanoo/WIZ Linux virtualizer. Point it at a folder whose "
                                      "subfolders each contain a game's .gpe and PNG icon, then double-click to play. "
                                      "The game renders in a separate SDL2 window owned by the same process."));
}

void MainWindow::appendOutput(const QString &text) {
    if (!m_output) return;
    m_output->moveCursor(QTextCursor::End);
    m_output->insertPlainText(text);
    m_output->moveCursor(QTextCursor::End);
}

void MainWindow::emulatorStarted() { updateActions(); }
void MainWindow::emulatorFinished(int) { updateActions(); }

void MainWindow::emulatorFailed(const QString &reason) {
    QMessageBox::warning(this, QStringLiteral("Launch failed"), reason);
    appendOutput(QStringLiteral("Launch failed: %1\n").arg(reason));
    updateActions();
}

void MainWindow::updateActions() {
    const bool running = m_core.isRunning();
    if (m_runAct) m_runAct->setEnabled(!running);
    if (m_stopAct) m_stopAct->setEnabled(running);
    if (m_killAct) m_killAct->setEnabled(running);
}

// ---- Settings persistence --------------------------------------------------

void MainWindow::loadSettings() {
    QSettings s;
    m_libraryFolder = s.value(QStringLiteral("library/folder")).toString();
    m_options.backend = s.value(QStringLiteral("runtime/backend"), QStringLiteral("sdl2")).toString();
    m_options.videoOutput = s.value(QStringLiteral("runtime/videoOutput"), QStringLiteral("auto")).toString();
    m_options.scaleMode = s.value(QStringLiteral("runtime/scaleMode"), QStringLiteral("keep-aspect")).toString();
    m_options.unwindMode = s.value(QStringLiteral("runtime/unwindMode"), QStringLiteral("sjlj")).toString();
    m_options.gameLogMode = s.value(QStringLiteral("runtime/gameLog"), QStringLiteral("auto")).toString();
    m_options.drmInitSuccess = s.value(QStringLiteral("runtime/drmInit"), QStringLiteral("auto")).toString();
    m_options.extraArgs = s.value(QStringLiteral("runtime/extraArgs")).toString();
    m_options.pointerScale = s.value(QStringLiteral("runtime/pointerScale"), 1).toInt();
    m_options.jit = s.value(QStringLiteral("runtime/jit"), true).toBool();
    m_options.fullscreen = s.value(QStringLiteral("runtime/fullscreen"), false).toBool();
    m_options.resizable = s.value(QStringLiteral("runtime/resizable"), true).toBool();
    m_options.showGameConsole = s.value(QStringLiteral("runtime/showGameConsole"), false).toBool();
}

void MainWindow::saveSettings() {
    QSettings s;
    s.setValue(QStringLiteral("library/folder"), m_libraryFolder);
    s.setValue(QStringLiteral("runtime/backend"), m_options.backend);
    s.setValue(QStringLiteral("runtime/videoOutput"), m_options.videoOutput);
    s.setValue(QStringLiteral("runtime/scaleMode"), m_options.scaleMode);
    s.setValue(QStringLiteral("runtime/unwindMode"), m_options.unwindMode);
    s.setValue(QStringLiteral("runtime/gameLog"), m_options.gameLogMode);
    s.setValue(QStringLiteral("runtime/drmInit"), m_options.drmInitSuccess);
    s.setValue(QStringLiteral("runtime/extraArgs"), m_options.extraArgs);
    s.setValue(QStringLiteral("runtime/pointerScale"), m_options.pointerScale);
    s.setValue(QStringLiteral("runtime/jit"), m_options.jit);
    s.setValue(QStringLiteral("runtime/fullscreen"), m_options.fullscreen);
    s.setValue(QStringLiteral("runtime/resizable"), m_options.resizable);
    s.setValue(QStringLiteral("runtime/showGameConsole"), m_options.showGameConsole);
}

void MainWindow::loadControlSettings() {
    QSettings s;
    m_keyboardMap = s.value(QStringLiteral("input/keyboardMap"), ControlConfigDialog::defaultKeyboardMap()).toString();
    m_gamepadMap = s.value(QStringLiteral("input/gamepadMap"), ControlConfigDialog::defaultGamepadMap()).toString();
}

void MainWindow::saveControlSettings() {
    QSettings s;
    s.setValue(QStringLiteral("input/keyboardMap"), m_keyboardMap);
    s.setValue(QStringLiteral("input/gamepadMap"), m_gamepadMap);
}
