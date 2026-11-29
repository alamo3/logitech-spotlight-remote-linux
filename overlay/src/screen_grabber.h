// Screen capture for the magnifier.
//
// Two ways of working:
//
//  * live  - Plasma Wayland. Our overlay windows are marked "exclude from
//            capture" in KWin, so the patch under the lens can be re-captured
//            continuously (KWin ScreenShot2.CaptureArea, a few ms each) without
//            the lens seeing itself. This is the same idea the Windows app
//            relies on with layered windows.
//  * still - everywhere else that can capture at all (X11): one full-screen
//            frame taken when the overlay appears; the lens magnifies that.
//
// Other Wayland compositors have no backend yet: available() is false.
#pragma once

#include <QDBusConnection>
#include <QImage>
#include <QObject>
#include <QRect>
#include <QString>
#include <QThreadPool>

class QScreen;

class ScreenGrabber : public QObject {
    Q_OBJECT
public:
    ScreenGrabber(bool wayland, bool allowLive, QObject *parent = nullptr);
    ~ScreenGrabber() override;

    bool available() const { return available_; }
    bool live() const { return live_; }

    // Still frame of one screen. `generation` comes back with the result so
    // stale ones can be dropped.
    void grab(QScreen *screen, quint64 generation);
    // Live patch: `area` in global logical coordinates.
    void grabArea(const QRect &area, quint64 generation);

signals:
    void grabbed(const QString &screenName, const QImage &frame, quint64 generation);
    void areaGrabbed(const QRect &area, const QImage &patch, quint64 generation);
    void areaFailed(quint64 generation);

private:
    bool installExclusion();
    void reportFailure(const QString &what, const QString &error);

    bool wayland_;
    bool available_ = false;
    bool live_ = false;
    bool failureLogged_ = false;
    QString scriptPath_;
    QDBusConnection bus_;      // private connection: blocking calls on the worker
    QThreadPool worker_;       // one thread, so captures are serialized
};
