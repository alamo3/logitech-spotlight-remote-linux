#include "overlay_window.h"

#include <QEnterEvent>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QPainterPath>
#include <QRadialGradient>
#include <QScreen>

#ifdef HAVE_LAYER_SHELL
#include <LayerShellQt/Window>
#endif

OverlayWindow::OverlayWindow(QScreen *screen, const Settings &settings, bool wayland)
    : settings_(settings), wayland_(wayland) {
    QSurfaceFormat format = requestedFormat();
    format.setAlphaBufferSize(8);
    setFormat(format);
    setScreen(screen);
    setTitle(QStringLiteral("Spotlight overlay"));
    setCursor(Qt::BlankCursor);   // the spot replaces the cursor

    Qt::WindowFlags flags = Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint |
                            Qt::WindowDoesNotAcceptFocus;
    if (!wayland_)
        flags |= Qt::Tool | Qt::X11BypassWindowManagerHint | Qt::WindowTransparentForInput;
    setFlags(flags);

#ifdef HAVE_LAYER_SHELL
    if (wayland_) {
        auto *layer = LayerShellQt::Window::get(this);
        layer->setLayer(LayerShellQt::Window::LayerOverlay);
        layer->setAnchors({LayerShellQt::Window::AnchorTop | LayerShellQt::Window::AnchorBottom |
                           LayerShellQt::Window::AnchorLeft | LayerShellQt::Window::AnchorRight});
        layer->setExclusiveZone(-1);   // cover panels too
        layer->setKeyboardInteractivity(LayerShellQt::Window::KeyboardInteractivityNone);
#ifdef LAYER_SHELL_HAS_ACTIVATE_ON_SHOW
        layer->setActivateOnShow(false);
#endif
        layer->setScope(QStringLiteral("spotlight-overlay"));
#ifdef LAYER_SHELL_HAS_SET_SCREEN
        layer->setScreen(screen);   // older versions follow QWindow::screen(), set above
#endif
    }
#endif
}

void OverlayWindow::setFrame(const QImage &frame) {
    frame_ = frame;
    patch_ = QImage();
    update();
}

void OverlayWindow::setLivePatch(const QImage &patch, const QRectF &covered,
                                 const QRectF &wanted) {
    patch_ = patch;
    patchCovered_ = covered;
    patchWanted_ = wanted;
    if (spot_)
        update(spotRect(*spot_));
}

void OverlayWindow::present() {
    spot_.reset();
    if (!wayland_)
        setGeometry(screen()->geometry());
    show();
}

QRect OverlayWindow::spotRect(const QPointF &pos) const {
    const int reach = (settings_.mode == Settings::Mode::Laser
                           ? settings_.laserSize * 2 : settings_.radius) + 3;
    return QRect(qRound(pos.x()) - reach, qRound(pos.y()) - reach, 2 * reach, 2 * reach);
}

void OverlayWindow::setSpot(const std::optional<QPointF> &pos) {
    if (pos == spot_)
        return;
    // repaint only where the spot was and where it is now
    QRegion dirty;
    if (spot_)
        dirty += spotRect(*spot_);
    if (pos)
        dirty += spotRect(*pos);
    spot_ = pos;
    update(dirty);
}

bool OverlayWindow::event(QEvent *event) {
    if (event->type() == QEvent::Enter)
        setSpot(static_cast<QEnterEvent *>(event)->position());
    else if (event->type() == QEvent::Leave)
        setSpot(std::nullopt);
    return QRasterWindow::event(event);
}

void OverlayWindow::mouseMoveEvent(QMouseEvent *event) { setSpot(event->position()); }

void OverlayWindow::mousePressEvent(QMouseEvent *) {
    // Cannot come from the remote while its button is held, so someone is
    // clicking with another mouse: get out of the way.
    emit dismissed();
}

void OverlayWindow::paintEvent(QPaintEvent *event) {
    QPainter painter(this);
    painter.setClipRegion(event->region());
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.setPen(Qt::NoPen);

    if (settings_.mode == Settings::Mode::Highlight) {
        const QColor shade(0, 0, 0, qRound(255 * settings_.dim));
        painter.fillRect(event->rect(), shade);
        if (spot_) {
            // clear circle with a soft edge
            QRadialGradient hole(*spot_, settings_.radius);
            hole.setColorAt(0.0, Qt::transparent);
            hole.setColorAt(0.90, Qt::transparent);
            hole.setColorAt(1.0, shade);
            painter.setBrush(hole);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.drawEllipse(*spot_, settings_.radius, settings_.radius);
        }
        return;
    }

    painter.fillRect(event->rect(), Qt::transparent);

    if (settings_.mode == Settings::Mode::Magnify) {
        // Nothing until the still frame has arrived (and so nothing of ours
        // is on screen while it is being captured).
        const bool live = !patch_.isNull() && !patchWanted_.isEmpty();
        if (!spot_ || (!live && frame_.isNull()) || width() <= 0)
            return;
        const qreal r = settings_.radius;
        const QRectF target(spot_->x() - r, spot_->y() - r, 2 * r, 2 * r);
        QPainterPath lens;
        lens.addEllipse(target);
        painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        painter.save();
        painter.setClipPath(lens, Qt::IntersectClip);
        painter.fillRect(target, Qt::black);   // beyond the screen edge
        if (live) {
            // the patch covers part of what was asked for: place it accordingly
            const qreal k = target.width() / patchWanted_.width();
            const QRectF where(target.x() + (patchCovered_.x() - patchWanted_.x()) * k,
                               target.y() + (patchCovered_.y() - patchWanted_.y()) * k,
                               patchCovered_.width() * k, patchCovered_.height() * k);
            painter.drawImage(where, patch_);
        } else {
            const qreal toFrame = qreal(frame_.width()) / width();   // logical -> frame pixels
            const qreal half = r / settings_.zoom * toFrame;
            const QRectF source(spot_->x() * toFrame - half, spot_->y() * toFrame - half,
                                2 * half, 2 * half);
            painter.drawImage(target, frame_, source);
        }
        painter.restore();
        painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(QColor(255, 255, 255, 230), 2));
        painter.drawEllipse(target.adjusted(1, 1, -1, -1));
        return;
    }

    // Laser: a solid dot with a glow, everything else untouched.
    if (spot_) {
        const qreal glow = settings_.laserSize * 2.0;
        QColor edge = settings_.laserColor;
        edge.setAlpha(0);
        QRadialGradient dot(*spot_, glow);
        dot.setColorAt(0.0, settings_.laserColor);
        dot.setColorAt(0.25, settings_.laserColor);
        QColor halo = settings_.laserColor;
        halo.setAlpha(90);
        dot.setColorAt(0.30, halo);
        dot.setColorAt(1.0, edge);
        painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
        painter.setBrush(dot);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.drawEllipse(*spot_, glow, glow);
    }
}
