// spotlight-overlay: draws the highlight / laser pointer while the Spotlight
// remote's main button is held. Driven by spotlightd's control socket.

#include <cstdio>

#include <QCommandLineParser>
#include <QDir>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QGuiApplication>
#include <QTimer>

#include "controller.h"
#include "daemon_client.h"
#include "screen_grabber.h"
#include "settings.h"

int main(int argc, char **argv) {
    // Started by systemd before the graphical session exported its display:
    // leave quietly (EX_TEMPFAIL) so the unit retries, instead of letting Qt
    // abort for want of a display.
    if (qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY") && qEnvironmentVariableIsEmpty("DISPLAY") &&
        qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {
        fputs("spotlight-overlay: no display yet (WAYLAND_DISPLAY / DISPLAY unset)\n", stderr);
        return 75;
    }
    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName(QStringLiteral("spotlight-overlay"));
    QGuiApplication::setApplicationVersion(QStringLiteral(OVERLAY_VERSION));
    QGuiApplication::setQuitOnLastWindowClosed(false);

    QCommandLineParser parser;
    parser.setApplicationDescription(
        QStringLiteral("On-screen highlight, magnifier and laser for the Logitech Spotlight remote."));
    parser.addHelpOption();
    parser.addVersionOption();
    QCommandLineOption configOption(QStringLiteral("config"), QStringLiteral("Settings file."),
                                    QStringLiteral("path"), Settings::defaultPath());
    QCommandLineOption modeOption(QStringLiteral("mode"), QStringLiteral("highlight, magnify or laser."),
                                  QStringLiteral("mode"));
    QCommandLineOption previewOption(
        QStringLiteral("preview"),
        QStringLiteral("Show the overlay for <seconds> without the remote, then exit."),
        QStringLiteral("seconds"));
    parser.addOptions({configOption, modeOption, previewOption});
    parser.process(app);

    const QString configPath = parser.value(configOption);
    Settings settings;
    for (const QString &problem : settings.load(configPath))
        qWarning("%s", qPrintable(problem));
    if (parser.isSet(modeOption) && !settings.setMode(parser.value(modeOption))) {
        qCritical("--mode: expected highlight, magnify or laser");
        return 2;
    }

    const QString platform = QGuiApplication::platformName();
    const bool wayland = platform.startsWith(QLatin1String("wayland"));
#ifndef HAVE_LAYER_SHELL
    if (wayland) {
        qCritical("built without LayerShellQt; run with QT_QPA_PLATFORM=xcb");
        return 1;
    }
#endif
    if (!wayland && platform != QLatin1String("xcb")) {
        qCritical("unsupported platform '%s'", qPrintable(platform));
        return 1;
    }
    qInfo("spotlight-overlay %s on %s, %lld screen(s)", OVERLAY_VERSION, qPrintable(platform),
          static_cast<long long>(QGuiApplication::screens().size()));

    ScreenGrabber grabber(wayland, settings.liveMagnify);
    if (!grabber.available() && settings.modes.contains(Settings::Mode::Magnify)) {
        qInfo("magnify is not available on this compositor; leaving it out");
        settings.disable(Settings::Mode::Magnify);
    }
    if (settings.modes.contains(Settings::Mode::Magnify))
        qInfo("magnify: %s", grabber.live() ? "live lens" : "still frame");
    Controller controller(settings, wayland, grabber);

    // Pick up edits to the settings file (spotlight-settings, or by hand)
    // without a restart. The directory is watched because editors and
    // spotlight-settings replace the file rather than rewrite it.
    QFileSystemWatcher watcher;
    QDir().mkpath(QFileInfo(configPath).absolutePath());
    watcher.addPath(QFileInfo(configPath).absolutePath());
    QTimer reload;
    reload.setSingleShot(true);
    reload.setInterval(150);   // several events arrive per save
    QObject::connect(&watcher, &QFileSystemWatcher::directoryChanged, &reload,
                     qOverload<>(&QTimer::start));
    QObject::connect(&reload, &QTimer::timeout, &app, [&] {
        Settings fresh;
        for (const QString &problem : fresh.load(configPath))
            qWarning("%s", qPrintable(problem));
        if (!grabber.available())
            fresh.disable(Settings::Mode::Magnify);
        settings = fresh;   // the file's `mode` becomes the active one again
        qInfo("settings reloaded (mode: %s)", qPrintable(settings.modeName()));
    });

    if (parser.isSet(previewOption)) {
        controller.begin();
        QTimer::singleShot(qMax(1, parser.value(previewOption).toInt()) * 1000, &app, [&] {
            controller.end();
            QGuiApplication::quit();
        });
        return app.exec();
    }

    DaemonClient client;
    QObject::connect(&client, &DaemonClient::holdStarted, &controller, [&](const QString &c) {
        if (c == QLatin1String("pointer"))
            controller.begin();
    });
    QObject::connect(&client, &DaemonClient::holdEnded, &controller, [&](const QString &c) {
        if (c == QLatin1String("pointer"))
            controller.end();
    });
    QObject::connect(&client, &DaemonClient::lost, &controller, &Controller::end);
    QObject::connect(&client, &DaemonClient::doubleClicked, &controller, [&] {
        // same as the vendor app: double-click moves to the next enabled mode
        settings.cycleMode();
        qInfo("pointer mode: %s", qPrintable(settings.modeName()));
        controller.flash(700);
    });
    return app.exec();
}
