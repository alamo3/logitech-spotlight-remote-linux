#include "settings.h"

#include <QDir>
#include <QFileInfo>
#include <QSaveFile>
#include <QTextStream>
#include <QSettings>
#include <QStandardPaths>

QString Settings::defaultPath() {
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) +
           QStringLiteral("/spotlightd/overlay.conf");
}

bool Settings::parseMode(const QString &name, Mode *out) {
    if (name == QLatin1String("highlight"))
        *out = Mode::Highlight;
    else if (name == QLatin1String("magnify"))
        *out = Mode::Magnify;
    else if (name == QLatin1String("laser"))
        *out = Mode::Laser;
    else
        return false;
    return true;
}

bool Settings::setMode(const QString &name) { return parseMode(name.trimmed(), &mode); }

QString Settings::modeName() const { return nameOf(mode); }

QString Settings::nameOf(Mode mode) {
    switch (mode) {
    case Mode::Highlight: return QStringLiteral("highlight");
    case Mode::Magnify: return QStringLiteral("magnify");
    case Mode::Laser: break;
    }
    return QStringLiteral("laser");
}

void Settings::disable(Mode unavailable) {
    modes.removeAll(unavailable);
    if (mode == unavailable)
        mode = modes.isEmpty() ? Mode::Highlight : modes.first();
}

void Settings::cycleMode() {
    if (modes.isEmpty())
        return;
    // indexOf is -1 when the active mode is not in the list: start at the front
    mode = modes.at((modes.indexOf(mode) + 1) % modes.size());
}

QStringList Settings::load(const QString &path) {
    QStringList problems;
    if (!QFileInfo::exists(path))
        return problems;
    QSettings file(path, QSettings::IniFormat);
    auto bad = [&](const char *key, const char *expected) {
        problems << QStringLiteral("%1: %2: expected %3").arg(path, QLatin1String(key),
                                                             QLatin1String(expected));
    };
    if (file.contains("mode") && !setMode(file.value("mode").toString()))
        bad("mode", "highlight, magnify or laser");
    if (file.contains("modes")) {
        // QSettings splits "a, b" into a list on its own
        QList<Mode> parsed;
        bool ok = true;
        for (const QString &name : file.value("modes").toStringList()) {
            Mode m;
            if (parseMode(name.trimmed(), &m)) {
                if (!parsed.contains(m))
                    parsed << m;
            } else {
                ok = false;
            }
        }
        if (ok && !parsed.isEmpty()) modes = parsed; else bad("modes", "a list of highlight, magnify, laser");
    }
    if (file.contains("radius")) {
        int v = file.value("radius").toInt();
        if (v >= 10 && v <= 2000) radius = v; else bad("radius", "10..2000");
    }
    if (file.contains("dim")) {
        bool ok = false;
        double v = file.value("dim").toDouble(&ok);
        if (ok && v >= 0.0 && v <= 1.0) dim = v; else bad("dim", "0..1");
    }
    if (file.contains("zoom")) {
        bool ok = false;
        double v = file.value("zoom").toDouble(&ok);
        if (ok && v >= 1.1 && v <= 10.0) zoom = v; else bad("zoom", "1.1..10");
    }
    if (file.contains("live_magnify"))
        liveMagnify = file.value("live_magnify").toBool();
    if (file.contains("laser_color")) {
        QColor c(file.value("laser_color").toString());
        if (c.isValid()) laserColor = c; else bad("laser_color", "a colour such as #ff2020");
    }
    if (file.contains("laser_size")) {
        int v = file.value("laser_size").toInt();
        if (v >= 2 && v <= 400) laserSize = v; else bad("laser_size", "2..400");
    }
    return problems;
}

QString Settings::save(const QString &path) const {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QStringList enabled;
    for (Mode m : modes)
        enabled << nameOf(m);
    QSaveFile file(path);   // replaces the file in one step
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
        return QStringLiteral("cannot write %1").arg(path);
    QTextStream out(&file);
    out << "; spotlight-overlay settings. See examples/overlay.conf in the source tree\n"
           "; for what each key means. Written by spotlight-settings.\n"
        << "mode = " << modeName() << "\n"
        << "modes = " << enabled.join(QStringLiteral(", ")) << "\n"
        << "radius = " << radius << "\n"
        << "dim = " << dim << "\n"
        << "zoom = " << zoom << "\n"
        << "live_magnify = " << (liveMagnify ? "true" : "false") << "\n"
        << "laser_color = " << laserColor.name() << "\n"
        << "laser_size = " << laserSize << "\n";
    out.flush();
    if (!file.commit())
        return QStringLiteral("cannot write %1").arg(path);
    return QString();
}
