#include "daemon_client.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QtLogging>

QString DaemonClient::socketPath() {
    QByteArray dir = qgetenv("XDG_RUNTIME_DIR");
    return QString::fromLocal8Bit(dir.isEmpty() ? QByteArray("/tmp") : dir) +
           QStringLiteral("/spotlightd.sock");
}

DaemonClient::DaemonClient(QObject *parent) : QObject(parent) {
    retry_.setInterval(2000);
    retry_.setSingleShot(true);
    connect(&retry_, &QTimer::timeout, this, &DaemonClient::connectToDaemon);
    connect(&socket_, &QLocalSocket::connected, this, [this] {
        announcedMissing_ = false;
        qInfo("connected to spotlightd");
        socket_.write("subscribe\n");
    });
    connect(&socket_, &QLocalSocket::readyRead, this, &DaemonClient::readLines);
    connect(&socket_, &QLocalSocket::disconnected, this, [this] {
        qInfo("spotlightd went away; retrying");
        emit lost();
        retry_.start();
    });
    connect(&socket_, &QLocalSocket::errorOccurred, this, [this] {
        if (socket_.state() != QLocalSocket::UnconnectedState)
            return;  // disconnected() handles an established connection
        if (!announcedMissing_)
            qInfo("spotlightd is not running (%s); waiting for it",
                  qPrintable(socketPath()));
        announcedMissing_ = true;
        retry_.start();
    });
    connectToDaemon();
}

void DaemonClient::connectToDaemon() {
    if (socket_.state() == QLocalSocket::UnconnectedState)
        socket_.connectToServer(socketPath());
}

void DaemonClient::readLines() {
    while (socket_.canReadLine()) {
        const QJsonObject message = QJsonDocument::fromJson(socket_.readLine()).object();
        const QString event = message.value(QLatin1String("event")).toString();
        const QString control = message.value(QLatin1String("control")).toString();
        if (event == QLatin1String("hold_start"))
            emit holdStarted(control);
        else if (event == QLatin1String("hold_end"))
            emit holdEnded(control);
        else if (event == QLatin1String("double_click"))
            emit doubleClicked();
        else if (event == QLatin1String("offline"))
            emit lost();
    }
}
