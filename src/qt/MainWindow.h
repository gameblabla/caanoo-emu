#ifndef CAANOO_QT_MAINWINDOW_H
#define CAANOO_QT_MAINWINDOW_H

#include <QMainWindow>

#include "EmulatorCore.h"

class QAction;
class QCloseEvent;
class QDockWidget;
class QLabel;
class QListView;
class QModelIndex;
class QPlainTextEdit;
class QSocketNotifier;
class QStandardItemModel;

// Game-library front end: scans a folder whose subfolders each hold a Caanoo/WIZ
// .gpe plus a PNG icon, and shows them in an icon-grid gallery.  Double-click (or
// Run) launches the selected title with the configured runtime settings.
class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);

    void setGamePath(const QString &path);        // queue a single .gpe for launch
    void setLibraryFolder(const QString &folder); // point the gallery at a folder

    // Async-signal-safe handler for SIGINT/SIGTERM; only writes to the self-pipe.
    static void posixSignalHandler(int sig);

public slots:
    void launchSelected();

protected:
    void closeEvent(QCloseEvent *event) override;

private slots:
    void onPosixSignal();
    void browseFolder();
    void openSingleGpe();
    void stopEmulator();
    void forceKill();
    void openSettings();
    void configureControls();
    void toggleLog(bool visible);
    void clearOutput();
    void showAbout();
    void appendOutput(const QString &text);
    void emulatorStarted();
    void emulatorFinished(int exitCode);
    void emulatorFailed(const QString &reason);
    void itemActivated(const QModelIndex &index);

private:
    void createMenusAndToolbar();
    void buildCentralUi();
    void loadLibrary(const QString &folder);
    void launchGpe(const QString &gpePath);
    QString selectedGpe() const;
    void updateActions();
    void loadSettings();
    void saveSettings();
    void loadControlSettings();
    void saveControlSettings();
    void setupSignalHandling();

    EmulatorCore m_core;
    QListView *m_view = nullptr;
    QStandardItemModel *m_model = nullptr;
    QLabel *m_status = nullptr;
    QPlainTextEdit *m_output = nullptr;
    QDockWidget *m_logDock = nullptr;
    QSocketNotifier *m_signalNotifier = nullptr;

    QAction *m_runAct = nullptr;
    QAction *m_stopAct = nullptr;
    QAction *m_killAct = nullptr;

    LaunchOptions m_options;   // persistent runtime settings (gpePath set per launch)
    QString m_libraryFolder;
    QString m_pendingGpe;      // single .gpe queued via command line / menu
    QString m_postRunDuplicateGpe;
    QString m_keyboardMap;
    QString m_gamepadMap;
    bool m_launchDispatchActive = false;
};

#endif
