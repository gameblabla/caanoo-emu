#include "EmulatorCore.h"

#include "caanoo_layer_main.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QEventLoop>
#include <QFileInfo>
#include <QTimer>

#include <memory>
#include <string>
#include <vector>

namespace {
void pumpQtEvents(void *) {
    /* Keep the emulated SDL pump non-blocking under the Qt frontend.  The
     * emulator/audio/video loop owns frame pacing; letting processEvents() wait
     * here adds avoidable latency compared with the standalone SDL2 path.
     */
    QCoreApplication::processEvents(QEventLoop::AllEvents);
}
}

EmulatorCore::EmulatorCore(QObject *parent) : QObject(parent) {}

EmulatorCore::~EmulatorCore() {
    if (m_running.load()) {
        caanoo_layer_request_stop(130);
    }
}

bool EmulatorCore::isRunning() const { return m_running.load(); }
QString EmulatorCore::program() const { return QCoreApplication::applicationFilePath(); }
QStringList EmulatorCore::arguments() const { return m_args; }

QStringList EmulatorCore::splitExtraArgs(const QString &extra) const {
    QStringList out;
    QString cur;
    bool quote = false;
    QChar quoteChar;
    for (int i = 0; i < extra.size(); ++i) {
        const QChar c = extra.at(i);
        if (quote) {
            if (c == quoteChar) {
                quote = false;
            } else if (c == QLatin1Char('\\') && i + 1 < extra.size()) {
                cur.append(extra.at(++i));
            } else {
                cur.append(c);
            }
        } else {
            if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
                quote = true;
                quoteChar = c;
            } else if (c.isSpace()) {
                if (!cur.isEmpty()) {
                    out << cur;
                    cur.clear();
                }
            } else if (c == QLatin1Char('\\') && i + 1 < extra.size()) {
                cur.append(extra.at(++i));
            } else {
                cur.append(c);
            }
        }
    }
    if (!cur.isEmpty()) out << cur;
    return out;
}

QStringList EmulatorCore::buildArguments(const LaunchOptions &o) const {
    QStringList a;
    if (o.jit) a << QStringLiteral("--jit");

    const QFileInfo gpeInfo(o.gpePath);
    a << QStringLiteral("--game-dir") << gpeInfo.absolutePath();
    a << QStringLiteral("--movieplayer") << QStringLiteral("ffmpeg");
    a << QStringLiteral("--movieplayer-layer") << QStringLiteral("composite");
    a << QStringLiteral("--movieplayer-composite-key") << QStringLiteral("auto");
    a << QStringLiteral("--movieplayer-startup-pause") << QStringLiteral("ignore-startup");
    a << QStringLiteral("--video-output") << (o.videoOutput.isEmpty() ? QStringLiteral("auto") : o.videoOutput);
    a << QStringLiteral("--gles-backend") << o.backend;
    a << QStringLiteral("--gles-window") << QStringLiteral("window");
    a << QStringLiteral("--target-fps") << QStringLiteral("60");
    a << QStringLiteral("--audio-output") << QStringLiteral("auto");
    a << QStringLiteral("--network") << QStringLiteral("off");
    a << QStringLiteral("--drm-init-success") << (o.drmInitSuccess.isEmpty() ? QStringLiteral("auto") : o.drmInitSuccess);
    a << QStringLiteral("--scale-mode") << o.scaleMode;
    a << QStringLiteral("--unwind-mode") << o.unwindMode;
    if (!o.keyboardMap.trimmed().isEmpty()) a << QStringLiteral("--keyboard-map") << o.keyboardMap.trimmed();
    if (!o.gamepadMap.trimmed().isEmpty()) a << QStringLiteral("--gamepad-map") << o.gamepadMap.trimmed();
    if (o.pointerScale > 1) a << QStringLiteral("--pointer-scale") << QString::number(o.pointerScale);

    if (o.fullscreen) a << QStringLiteral("--fullscreen");
    a << (o.resizable ? QStringLiteral("--resizable") : QStringLiteral("--no-resizable"));
    a << QStringLiteral("--game-log") << (o.showGameConsole ? QStringLiteral("console") : o.gameLogMode);
    a << splitExtraArgs(o.extraArgs);
    a << o.gpePath;
    return a;
}

void EmulatorCore::start(const LaunchOptions &options) {
    bool expected = false;
    if (!m_running.compare_exchange_strong(expected, true)) return;
    if (options.gpePath.isEmpty() || !QFileInfo::exists(options.gpePath)) {
        m_running.store(false);
        emit launchFailed(QStringLiteral("Select a valid .gpe file."));
        return;
    }

    m_args = buildArguments(options);
    QStringList displayArgs;
    displayArgs << QCoreApplication::applicationFilePath() << m_args;
    emit outputReady(QStringLiteral("Running integrated emulator: %1\n").arg(displayArgs.join(QLatin1Char(' '))));

    auto argvStorage = std::make_shared<std::vector<std::string>>();
    argvStorage->reserve(static_cast<size_t>(m_args.size()) + 1u);
    argvStorage->push_back(QCoreApplication::applicationFilePath().toLocal8Bit().constData());
    for (const QString &arg : m_args) {
        argvStorage->push_back(arg.toLocal8Bit().constData());
    }

    emit statusChanged(QStringLiteral("Starting emulator"));
    emit statusChanged(QStringLiteral("Emulator running"));
    emit started();

    std::vector<char *> argv;
    argv.reserve(argvStorage->size());
    for (std::string &s : *argvStorage) {
        argv.push_back(s.data());
    }

    caanoo_layer_set_event_pump(pumpQtEvents, nullptr);
    const int rc = caanoo_layer_main(static_cast<int>(argv.size()), argv.data());
    caanoo_layer_set_event_pump(nullptr, nullptr);

    m_running.store(false);
    emit statusChanged(QStringLiteral("Emulator exited with code %1").arg(rc));
    emit finished(rc);
}

void EmulatorCore::stop() {
    if (!isRunning()) return;
    emit statusChanged(QStringLiteral("Stop requested"));
    caanoo_layer_request_stop(0);
    QTimer::singleShot(1500, this, [this] {
        if (isRunning()) {
            emit outputReady(QStringLiteral("Runtime did not exit after stop request; requesting force stop.\n"));
            caanoo_layer_request_stop(130);
        }
    });
}

void EmulatorCore::killNow() {
    if (!isRunning()) return;
    emit statusChanged(QStringLiteral("Force stop requested"));
    caanoo_layer_request_stop(130);
}

bool EmulatorCore::updateInputMaps(const QString &keyboardMap, const QString &gamepadMap) {
    if (!isRunning()) return false;
    const QByteArray keyboardBytes = keyboardMap.trimmed().toLocal8Bit();
    const QByteArray gamepadBytes = gamepadMap.trimmed().toLocal8Bit();
    return caanoo_layer_update_input_maps(keyboardBytes.constData(), gamepadBytes.constData());
}
