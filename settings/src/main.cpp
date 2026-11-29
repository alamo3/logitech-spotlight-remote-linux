// spotlight-settings: edits ~/.config/spotlightd/config and overlay.conf and
// tells the running daemon to reload. The overlay notices its file changing.

#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <cstdio>

#include <QTabWidget>
#include <QTimer>

#include "main_window.h"

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("spotlight-settings"));
    QApplication::setApplicationDisplayName(QStringLiteral("Spotlight Remote"));
    QApplication::setApplicationVersion(QStringLiteral(SETTINGS_VERSION));
    QApplication::setDesktopFileName(QStringLiteral("spotlight-settings"));

    QCommandLineParser parser;
    parser.setApplicationDescription(
        QStringLiteral("Settings for the Logitech Spotlight presentation remote."));
    parser.addHelpOption();
    parser.addVersionOption();
    QCommandLineOption daemonConfig(
        QStringLiteral("daemon-config"), QStringLiteral("spotlightd configuration file."),
        QStringLiteral("path"), QString::fromStdString(spotlight::Config::default_path()));
    QCommandLineOption overlayConfig(
        QStringLiteral("overlay-config"), QStringLiteral("spotlight-overlay settings file."),
        QStringLiteral("path"), Settings::defaultPath());
    // development aid: write a picture of every tab into a directory and exit
    QCommandLineOption renderTo(QStringLiteral("render-to"),
                                QStringLiteral("Save a PNG of each tab to <dir>, then exit."),
                                QStringLiteral("dir"));
    // development aid: do what the Apply button does, print the outcome, exit
    QCommandLineOption applyNow(QStringLiteral("apply"),
                                QStringLiteral("Save the settings as loaded and exit."));
    parser.addOptions({daemonConfig, overlayConfig, renderTo, applyNow});
    parser.process(app);

    MainWindow window(parser.value(daemonConfig), parser.value(overlayConfig));
    if (parser.isSet(renderTo)) {
        QDir().mkpath(parser.value(renderTo));
        window.resize(window.sizeHint());
        for (int i = 0; i < window.tabs()->count(); ++i) {
            window.tabs()->setCurrentIndex(i);
            QApplication::processEvents();
            window.grab().save(QStringLiteral("%1/tab-%2.png").arg(parser.value(renderTo)).arg(i));
        }
        return 0;
    }
    if (parser.isSet(applyNow)) {
        const bool saved = window.apply();
        // give the daemon's answer time to arrive
        QTimer::singleShot(1800, &app, &QApplication::quit);
        app.exec();
        fprintf(stderr, "%s\n", qPrintable(window.message()));
        return saved ? 0 : 1;
    }
    window.show();
    return app.exec();
}
