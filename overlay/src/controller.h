// Shows the overlay on every screen while the remote's main button is held.
#pragma once

#include <memory>
#include <vector>

#include <QElapsedTimer>
#include <QObject>
#include <QTimer>

#include "overlay_window.h"
#include "screen_grabber.h"
#include "settings.h"

class Controller : public QObject {
    Q_OBJECT
public:
    Controller(const Settings &settings, bool wayland, ScreenGrabber &grabber,
               QObject *parent = nullptr);

    void begin();   // hold started: show the overlay
    void end();     // hold ended (or lost): hide it
    // Show the overlay briefly so a mode change is visible; a hold that starts
    // meanwhile takes over.
    void flash(int milliseconds);

private:
    void rebuildWindows();
    void show();
    void captureFrames();
    void captureLive();   // one patch under the lens; re-armed by the timer
    void hide();
    void pollPointer();   // X11 only

    const Settings &settings_;
    bool wayland_;
    bool active_ = false;    // overlay mapped
    bool holding_ = false;   // mapped because of a hold, not a flash
    std::vector<std::unique_ptr<OverlayWindow>> windows_;
    QTimer poll_;
    QTimer flash_;
    QTimer live_;
    bool liveBusy_ = false;
    int livePatches_ = 0;                   // since the overlay was shown (debug output)
    QElapsedTimer liveClock_;
    OverlayWindow *liveWindow_ = nullptr;   // window the pending patch is for
    QRectF liveWanted_;                     // what it asked for, window coordinates
    ScreenGrabber &grabber_;
    quint64 generation_ = 0;   // identifies the current showing, for capture results
};
