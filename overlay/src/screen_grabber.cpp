#include "screen_grabber.h"

#include <cerrno>

#include <QCoreApplication>
#include <QDBusArgument>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusReply>
#include <QDBusUnixFileDescriptor>
#include <QFile>
#include <QPixmap>
#include <QPointer>
#include <QScreen>
#include <QStandardPaths>
#include <QVariantMap>

#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

namespace {

const QString kKWin = QStringLiteral("org.kde.KWin");
const QString kScriptName = QStringLiteral("spotlight-overlay-exclude");

// KWin script: keep every window of ours out of screen captures. The windows
// are re-created each time the overlay is shown, hence windowAdded.
const char kExclusionScript[] =
    "function mark(w) {\n"
    "    if (w && w.resourceClass == \"spotlight-overlay\")\n"
    "        w.excludeFromCapture = true;\n"
    "}\n"
    "workspace.windowList().forEach(mark);\n"
    "workspace.windowAdded.connect(mark);\n";

// Calls a ScreenShot2 capture method (which takes a pipe as its last argument)
// and reads the raw image KWin streams back. Runs on the worker thread.
QImage kwinCapture(QDBusConnection &bus, const QString &method, const QVariantList &args,
                   QString *error) {
    int fds[2];
    if (::pipe2(fds, O_CLOEXEC) != 0) {
        *error = QStringLiteral("pipe failed");
        return {};
    }
    QDBusMessage call = QDBusMessage::createMethodCall(
        kKWin, QStringLiteral("/org/kde/KWin/ScreenShot2"),
        QStringLiteral("org.kde.KWin.ScreenShot2"), method);
    call.setArguments(args);
    call << QVariantMap{{QStringLiteral("native-resolution"), true}}
         << QVariant::fromValue(QDBusUnixFileDescriptor(fds[1]));   // duplicates the fd
    const QDBusMessage reply = bus.call(call, QDBus::Block, 3000);
    ::close(fds[1]);

    QImage image;
    if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().isEmpty()) {
        *error = reply.errorName() + QStringLiteral(": ") + reply.errorMessage();
    } else {
        const QVariantMap meta = qdbus_cast<QVariantMap>(reply.arguments().constFirst());
        const int width = meta.value(QStringLiteral("width")).toInt();
        const int height = meta.value(QStringLiteral("height")).toInt();
        const int stride = meta.value(QStringLiteral("stride")).toInt();
        const auto format = static_cast<QImage::Format>(meta.value(QStringLiteral("format")).toInt());
        QImage frame(width, height, format);
        if (frame.isNull() || stride < frame.bytesPerLine()) {
            *error = QStringLiteral("unexpected image description from KWin");
        } else {
            // stride * height raw bytes follow the reply
            QByteArray row(stride, Qt::Uninitialized);
            bool ok = true;
            for (int y = 0; y < height && ok; ++y) {
                int got = 0;
                while (got < stride) {
                    pollfd p{fds[0], POLLIN, 0};
                    if (::poll(&p, 1, 2000) <= 0) { ok = false; break; }
                    const ssize_t n = ::read(fds[0], row.data() + got, stride - got);
                    if (n <= 0 && !(n < 0 && errno == EINTR)) { ok = false; break; }
                    if (n > 0) got += static_cast<int>(n);
                }
                if (ok)
                    memcpy(frame.scanLine(y), row.constData(), frame.bytesPerLine());
            }
            if (ok)
                image = frame;
            else
                *error = QStringLiteral("screen data from KWin was cut short");
        }
    }
    ::close(fds[0]);
    return image;
}

}  // namespace

ScreenGrabber::ScreenGrabber(bool wayland, bool allowLive, QObject *parent)
    : QObject(parent), wayland_(wayland),
      bus_(wayland ? QDBusConnection::connectToBus(QDBusConnection::SessionBus,
                                                   QStringLiteral("spotlight-overlay-capture"))
                   : QDBusConnection(QStringLiteral("spotlight-overlay-unused"))) {
    worker_.setMaxThreadCount(1);
    worker_.setExpiryTimeout(-1);
    if (!wayland_) {
        available_ = true;
        return;
    }
    auto *iface = QDBusConnection::sessionBus().interface();
    available_ = iface && iface->isServiceRegistered(kKWin);
    if (available_ && allowLive) {
        live_ = installExclusion();
        if (!live_)
            qInfo("magnify: KWin would not take the capture-exclusion script; "
                  "using a still frame instead of a live lens");
    }
}

ScreenGrabber::~ScreenGrabber() {
    worker_.waitForDone(4000);
    if (!scriptPath_.isEmpty()) {
        QDBusMessage unload = QDBusMessage::createMethodCall(
            kKWin, QStringLiteral("/Scripting"), QStringLiteral("org.kde.kwin.Scripting"),
            QStringLiteral("unloadScript"));
        unload << kScriptName;
        QDBusConnection::sessionBus().call(unload, QDBus::Block, 1000);
        QFile::remove(scriptPath_);
    }
    if (wayland_)
        QDBusConnection::disconnectFromBus(QStringLiteral("spotlight-overlay-capture"));
}

bool ScreenGrabber::installExclusion() {
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (dir.isEmpty())
        return false;
    const QString path = dir + QStringLiteral("/spotlight-overlay-exclude.js");
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
        file.write(kExclusionScript) < 0)
        return false;
    file.close();

    QDBusConnection session = QDBusConnection::sessionBus();
    auto scripting = [&](const QString &method) {
        return QDBusMessage::createMethodCall(kKWin, QStringLiteral("/Scripting"),
                                              QStringLiteral("org.kde.kwin.Scripting"), method);
    };
    // a copy left behind by an earlier run that did not exit cleanly
    QDBusMessage stale = scripting(QStringLiteral("unloadScript"));
    stale << kScriptName;
    session.call(stale, QDBus::Block, 1000);

    QDBusMessage load = scripting(QStringLiteral("loadScript"));
    load << path << kScriptName;
    const QDBusReply<int> id = session.call(load, QDBus::Block, 2000);
    if (!id.isValid() || id.value() < 0) {
        QFile::remove(path);
        return false;
    }
    scriptPath_ = path;
    QDBusMessage run = QDBusMessage::createMethodCall(
        kKWin, QStringLiteral("/Scripting/Script%1").arg(id.value()),
        QStringLiteral("org.kde.kwin.Script"), QStringLiteral("run"));
    return session.call(run, QDBus::Block, 2000).type() == QDBusMessage::ReplyMessage;
}

void ScreenGrabber::reportFailure(const QString &what, const QString &error) {
    if (!failureLogged_)
        qWarning("magnify: cannot capture %s: %s", qPrintable(what), qPrintable(error));
    failureLogged_ = true;
}

void ScreenGrabber::grab(QScreen *screen, quint64 generation) {
    if (!available_ || !screen)
        return;
    const QString name = screen->name();
    if (!wayland_) {
        emit grabbed(name, screen->grabWindow(0).toImage(), generation);
        return;
    }
    QPointer<ScreenGrabber> self(this);
    worker_.start([this, self, name, generation] {
        QString error;
        QImage frame = kwinCapture(bus_, QStringLiteral("CaptureScreen"), {name}, &error);
        QMetaObject::invokeMethod(qApp, [self, name, frame, generation, error] {
            if (!self)
                return;
            if (frame.isNull())
                self->reportFailure(QStringLiteral("screen ") + name, error);
            else
                emit self->grabbed(name, frame, generation);
        }, Qt::QueuedConnection);
    });
}

void ScreenGrabber::grabArea(const QRect &area, quint64 generation) {
    if (!live_ || area.isEmpty()) {
        emit areaFailed(generation);
        return;
    }
    QPointer<ScreenGrabber> self(this);
    worker_.start([this, self, area, generation] {
        QString error;
        QImage patch = kwinCapture(bus_, QStringLiteral("CaptureArea"),
                                   {area.x(), area.y(), static_cast<uint>(area.width()),
                                    static_cast<uint>(area.height())}, &error);
        QMetaObject::invokeMethod(qApp, [self, area, patch, generation, error] {
            if (!self)
                return;
            if (patch.isNull()) {
                self->reportFailure(QStringLiteral("the area under the lens"), error);
                emit self->areaFailed(generation);
            } else {
                emit self->areaGrabbed(area, patch, generation);
            }
        }, Qt::QueuedConnection);
    });
}
