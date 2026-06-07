#include "MainWindow.h"

#include <QApplication>
#include <QByteArray>
#include <QDir>
#include <QFileInfo>
#include <QIcon>
#include <QList>
#include <QTimer>

#include <unistd.h>
#include <vector>

namespace {

static bool isBundledRuntimeLibDir(const QByteArray &entry) {
    if (entry.isEmpty()) return false;
    const QString path = QDir::cleanPath(QString::fromLocal8Bit(entry));
    return path.endsWith(QStringLiteral("/third_party/build/lib")) ||
           path == QStringLiteral("third_party/build/lib") ||
           path == QStringLiteral("./third_party/build/lib");
}

static QByteArray sanitizedLdLibraryPath(bool *changed = nullptr) {
    if (changed) *changed = false;
    const QByteArray oldValue = qgetenv("LD_LIBRARY_PATH");
    if (oldValue.isEmpty()) return QByteArray();

    QList<QByteArray> kept;
    for (const QByteArray &entry : oldValue.split(':')) {
        if (isBundledRuntimeLibDir(entry)) {
            if (changed) *changed = true;
            continue;
        }
        kept.push_back(entry);
    }

    QByteArray joined;
    for (const QByteArray &entry : kept) {
        if (!joined.isEmpty()) joined.append(':');
        joined.append(entry);
    }
    return joined;
}

static void sanitizeLoaderBeforeQtPlugins(int argc, char **argv) {
    /* Qt loads its Wayland/EGL integration after QApplication starts.  If the
     * process was launched with third_party/build/lib in LD_LIBRARY_PATH, Qt can
     * dlopen the bundled gles1vk libEGL.so.1 before the emulator has selected a
     * provider.  glibc caches LD_LIBRARY_PATH at exec time, so change it and
     * exec this same Qt binary once before QApplication.  This is still an
     * in-process emulator path: caanoo_layer_main() is called directly later.
     */
    if (qEnvironmentVariableIsSet("CAANOO_QT_LD_SANITIZED")) return;

    bool changed = false;
    const QByteArray newLd = sanitizedLdLibraryPath(&changed);
    if (!changed) return;

    if (newLd.isEmpty()) qunsetenv("LD_LIBRARY_PATH");
    else qputenv("LD_LIBRARY_PATH", newLd);
    qputenv("CAANOO_QT_LD_SANITIZED", "1");

#if defined(__linux__)
    const QByteArray exe = QFileInfo(QStringLiteral("/proc/self/exe")).exists()
                          ? QByteArray("/proc/self/exe")
                          : QFileInfo(QString::fromLocal8Bit(argv[0])).absoluteFilePath().toLocal8Bit();
#else
    const QByteArray exe = QFileInfo(QString::fromLocal8Bit(argv[0])).absoluteFilePath().toLocal8Bit();
#endif
    std::vector<char *> args;
    args.reserve(static_cast<size_t>(argc) + 1u);
    for (int i = 0; i < argc; ++i) args.push_back(argv[i]);
    args.push_back(nullptr);
    execv(exe.constData(), args.data());
}

} // namespace

int main(int argc, char **argv) {
    // Keep SDL from installing its own SIGINT/SIGTERM handlers when a game starts
    // SDL.  Otherwise SDL swallows Ctrl+C into an SDL_QUIT the in-process guest may
    // never act on, so the terminal interrupt appears to do nothing.  MainWindow
    // installs handlers that stop the runtime and release the host window/audio.
    qputenv("SDL_NO_SIGNAL_HANDLERS", "1");

    // The launcher is a raster-widget gallery and needs no GL/EGL itself.  If the
    // Qt xcb platform plugin loads its GL integration it pulls in the *system*
    // GLVND libEGL.so.1 / libGLESv1_CM.so.1; once those sonames are resolved, the
    // in-process emulator's dlopen() of the bundled gles1vk EGL/GLES returns the
    // already-loaded system copies instead, so the game falls back to the system
    // Mesa path and renders a black window (and fails outright on some drivers).
    // Disabling the xcb GL integration keeps those sonames free for gles1vk.
    if (!qEnvironmentVariableIsSet("QT_XCB_GL_INTEGRATION"))
        qputenv("QT_XCB_GL_INTEGRATION", "none");

    sanitizeLoaderBeforeQtPlugins(argc, argv);
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("GPH Caanoo/WIZ"));
    QApplication::setApplicationDisplayName(QStringLiteral("GPH Caanoo/WIZ"));
    QApplication::setOrganizationName(QStringLiteral("GPH Caanoo WIZ"));
    QApplication::setWindowIcon(QIcon(QStringLiteral(":/icons/caanoo.png")));
    MainWindow w;
    bool autoStart = false;
    if (argc > 1) {
        const QString arg = QString::fromLocal8Bit(argv[1]);
        const QFileInfo info(arg);
        if (info.isDir()) {
            w.setLibraryFolder(info.absoluteFilePath());
        } else if (info.exists()) {
            w.setGamePath(info.absoluteFilePath());
            autoStart = true;
        }
    }
    w.show();
    if (autoStart) QTimer::singleShot(0, &w, SLOT(launchSelected()));
    return app.exec();
}
