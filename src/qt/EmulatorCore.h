#ifndef CAANOO_QT_EMULATORCORE_H
#define CAANOO_QT_EMULATORCORE_H

#include <atomic>

#include <QObject>
#include <QString>
#include <QStringList>

struct LaunchOptions {
    QString gpePath;
    QString backend;
    QString videoOutput;
    QString scaleMode;
    QString unwindMode;
    QString gameLogMode;
    QString drmInitSuccess;
    QString extraArgs;
    QString keyboardMap;
    QString gamepadMap;
    bool jit = false;
    bool fullscreen = false;
    bool resizable = true;
    bool useBundledLibraries = true;
    bool showGameConsole = false;
    int pointerScale = 1;
};

// In-process controller for the Qt6 application. The emulator core is linked
// into this executable and runs cooperatively on Qt's GUI thread so SDL/EGL
// window ownership stays on the process main thread.
class EmulatorCore : public QObject {
    Q_OBJECT
public:
    explicit EmulatorCore(QObject *parent = nullptr);
    ~EmulatorCore() override;

    bool isRunning() const;
    QString program() const;
    QStringList arguments() const;

public slots:
    void start(const LaunchOptions &options);
    void stop();
    void killNow();
    bool updateInputMaps(const QString &keyboardMap, const QString &gamepadMap);

signals:
    void outputReady(const QString &text);
    void statusChanged(const QString &text);
    void started();
    void finished(int exitCode);
    void launchFailed(const QString &reason);

private:
    QStringList splitExtraArgs(const QString &extra) const;
    QStringList buildArguments(const LaunchOptions &options) const;

    std::atomic_bool m_running{false};
    QStringList m_args;
};

#endif
