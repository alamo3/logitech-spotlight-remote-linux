#include "daemon_link.h"

#include <memory>

#include <QJsonDocument>
#include <QLocalSocket>
#include <QTimer>

void DaemonLink::request(const QString &command,
                         std::function<void(bool, const QJsonObject &)> done) {
    QByteArray dir = qgetenv("XDG_RUNTIME_DIR");
    const QString path = QString::fromLocal8Bit(dir.isEmpty() ? QByteArray("/tmp") : dir) +
                         QStringLiteral("/spotlightd.sock");

    auto *socket = new QLocalSocket(this);
    // exactly one call of `done`, whichever of reply / error / timeout is first
    auto finished = std::make_shared<bool>(false);
    auto finish = [socket, finished, done](bool reached, const QJsonObject &reply) {
        if (*finished)
            return;
        *finished = true;
        done(reached, reply);
        socket->deleteLater();
    };
    connect(socket, &QLocalSocket::connected, socket,
            [socket, command] { socket->write(command.toUtf8() + '\n'); });
    connect(socket, &QLocalSocket::readyRead, socket, [socket, finish] {
        if (socket->canReadLine())
            finish(true, QJsonDocument::fromJson(socket->readLine()).object());
    });
    connect(socket, &QLocalSocket::errorOccurred, socket, [finish] { finish(false, {}); });
    QTimer::singleShot(1500, socket, [finish] { finish(false, {}); });
    socket->connectToServer(path);
}
