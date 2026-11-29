#pragma once

#include <QColor>
#include <QList>
#include <QString>
#include <QStringList>

struct Settings {
    enum class Mode { Highlight, Magnify, Laser };

    Mode mode = Mode::Highlight;                          // the active mode
    // what double-click cycles through, in order
    QList<Mode> modes{Mode::Highlight, Mode::Magnify, Mode::Laser};
    int radius = 150;              // highlight / magnifier circle radius, logical pixels
    double zoom = 2.0;             // magnifier factor
    bool liveMagnify = true;       // re-capture under the lens continuously where possible
    double dim = 0.65;             // highlight: darkness of the rest of the screen, 0..1
    QColor laserColor{255, 30, 30};
    int laserSize = 16;            // laser dot diameter, logical pixels

    // ~/.config/spotlightd/overlay.conf
    // (INI: mode, modes, radius, dim, zoom, live_magnify, laser_color, laser_size)
    static QString defaultPath();
    QStringList load(const QString &path);   // returns problems found
    // Writes every key (comments in an existing file are not kept). Returns an
    // error message, empty on success.
    QString save(const QString &path) const;
    static QString nameOf(Mode mode);
    bool setMode(const QString &name);
    void cycleMode();                 // next entry of `modes`
    QString modeName() const;
    void disable(Mode unavailable);   // drop a mode this session cannot provide

    static bool parseMode(const QString &name, Mode *out);
};
