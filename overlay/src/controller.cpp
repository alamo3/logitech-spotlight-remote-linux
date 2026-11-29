#include "controller.h"

#include <QCursor>
#include <QGuiApplication>
#include <QScreen>

Controller::Controller(const Settings &settings, bool wayland, ScreenGrabber &grabber,
                       QObject *parent)
    : QObject(parent), settings_(settings), wayland_(wayland), grabber_(grabber) {
    connect(&grabber_, &ScreenGrabber::grabbed, this,
            [this](const QString &screenName, const QImage &frame, quint64 generation) {
                if (!active_ || generation != generation_)
                    return;   // from an earlier showing
                qDebug("magnify: frame %dx%d for %s", frame.width(), frame.height(),
                       qPrintable(screenName));
                for (auto &window : windows_)
                    if (window->screen() && window->screen()->name() == screenName)
                        window->setFrame(frame);
            });
    connect(qGuiApp, &QGuiApplication::screenAdded, this, &Controller::rebuildWindows);
    connect(qGuiApp, &QGuiApplication::screenRemoved, this, &Controller::rebuildWindows);
    rebuildWindows();

    // X11 lets any client ask where the pointer is; ~120 Hz while visible.
    poll_.setInterval(8);
    connect(&poll_, &QTimer::timeout, this, &Controller::pollPointer);

    // Live magnify: ask for the next patch as soon as the previous one is in,
    // at most once per 16 ms.
    live_.setInterval(16);
    connect(&live_, &QTimer::timeout, this, &Controller::captureLive);
    connect(&grabber_, &ScreenGrabber::areaGrabbed, this,
            [this](const QRect &area, const QImage &patch, quint64 generation) {
                liveBusy_ = false;
                if (!active_ || generation != generation_)
                    return;
                ++livePatches_;
                for (auto &window : windows_)
                    if (window.get() == liveWindow_) {
                        const QPoint origin = window->screen()->geometry().topLeft();
                        window->setLivePatch(patch, QRectF(area.translated(-origin)), liveWanted_);
                    }
            });
    connect(&grabber_, &ScreenGrabber::areaFailed, this, [this](quint64) { liveBusy_ = false; });

    flash_.setSingleShot(true);
    connect(&flash_, &QTimer::timeout, this, [this] {
        if (!holding_)
            hide();
    });
}

void Controller::rebuildWindows() {
    const bool wasActive = active_;
    hide();
    windows_.clear();
    for (QScreen *screen : QGuiApplication::screens()) {
        auto window = std::make_unique<OverlayWindow>(screen, settings_, wayland_);
        connect(window.get(), &OverlayWindow::dismissed, this, &Controller::end);
        windows_.push_back(std::move(window));
    }
    if (wasActive)
        show();
}

void Controller::begin() {
    holding_ = true;
    flash_.stop();
    show();
}

void Controller::end() {
    holding_ = false;
    flash_.stop();
    hide();
}

void Controller::flash(int milliseconds) {
    if (holding_)
        return;
    if (active_) {
        // already flashing: repaint in the new mode. Hide first so a capture
        // for the magnifier does not include what we are drawing now.
        hide();
    }
    show();
    flash_.start(milliseconds);
}

void Controller::show() {
    if (active_)
        return;
    active_ = true;
    ++generation_;
    for (auto &window : windows_)
        window->setFrame(QImage());
    // X11 grabs synchronously, so do it before our windows are on screen. On
    // Wayland the windows go up first (they draw nothing until a frame
    // arrives) so the pointer position is known as early as possible.
    if (!wayland_)
        captureFrames();
    for (auto &window : windows_)
        window->present();
    if (wayland_)
        captureFrames();
    if (settings_.mode == Settings::Mode::Magnify && grabber_.live()) {
        livePatches_ = 0;
        liveClock_.start();
        live_.start();
    }
    if (!wayland_) {
        pollPointer();
        poll_.start();
    }
}

void Controller::hide() {
    if (!active_)
        return;
    active_ = false;
    poll_.stop();
    if (live_.isActive())
        qDebug("magnify: %d live patches in %lld ms", livePatches_,
               static_cast<long long>(liveClock_.elapsed()));
    live_.stop();
    liveWindow_ = nullptr;
    for (auto &window : windows_)
        window->hide();
}

void Controller::captureLive() {
    if (!active_ || liveBusy_ || settings_.mode != Settings::Mode::Magnify)
        return;
    for (auto &window : windows_) {
        if (!window->spot() || !window->screen())
            continue;
        const qreal half = settings_.radius / settings_.zoom;
        const QPointF c = *window->spot();
        // whole logical pixels, so the patch lines up with what was asked for
        const QRect wanted = QRectF(c.x() - half, c.y() - half, 2 * half, 2 * half).toAlignedRect();
        const QRect screenRect(QPoint(0, 0), window->screen()->geometry().size());
        const QRect covered = wanted.intersected(screenRect);
        if (covered.isEmpty())
            return;
        liveBusy_ = true;
        liveWindow_ = window.get();
        liveWanted_ = wanted;
        grabber_.grabArea(covered.translated(window->screen()->geometry().topLeft()), generation_);
        return;
    }
}

void Controller::captureFrames() {
    // live mode never needs the full still frame
    if (settings_.mode != Settings::Mode::Magnify || grabber_.live())
        return;
    for (auto &window : windows_)
        grabber_.grab(window->screen(), generation_);
}

void Controller::pollPointer() {
    const QPoint global = QCursor::pos();
    for (auto &window : windows_) {
        if (window->geometry().contains(global))
            window->setSpot(QPointF(window->mapFromGlobal(global)));
        else
            window->setSpot(std::nullopt);
    }
}
