// One full-screen, translucent overlay surface on one screen.
//
// Wayland: a layer-shell surface in the overlay layer. It is only mapped while
// the remote's main button is held and takes pointer input for that time,
// because a Wayland client is only told where the pointer is while the pointer
// is over one of its own input-accepting surfaces.
//
// X11: an unmanaged, always-on-top window that never takes input; the
// controller polls the global pointer position instead.
#pragma once

#include <optional>

#include <QImage>
#include <QPointF>
#include <QRasterWindow>

#include "settings.h"

class OverlayWindow : public QRasterWindow {
    Q_OBJECT
public:
    OverlayWindow(QScreen *screen, const Settings &settings, bool wayland);

    void present();                                   // map, covering the screen
    void setSpot(const std::optional<QPointF> &pos);  // window coordinates
    void setFrame(const QImage &frame);               // still of this screen, for magnify
    // Live magnify: `patch` shows `covered` (window coordinates), which is the
    // part of `wanted`, the area the lens asked for, that lies on this screen.
    void setLivePatch(const QImage &patch, const QRectF &covered, const QRectF &wanted);
    const std::optional<QPointF> &spot() const { return spot_; }

signals:
    void dismissed();   // a mouse button was pressed on the overlay

protected:
    bool event(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;

private:
    QRect spotRect(const QPointF &pos) const;

    const Settings &settings_;
    bool wayland_;
    std::optional<QPointF> spot_;
    QImage frame_;
    QImage patch_;
    QRectF patchCovered_, patchWanted_;
};
