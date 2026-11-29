// One-shot commands to spotlightd's control socket.
#pragma once

#include <functional>

#include <QJsonObject>
#include <QObject>
#include <QString>

class DaemonLink : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
    // Sends one command line. `done` gets reached=false when the daemon is not
    // running or does not answer, otherwise the JSON reply.
    void request(const QString &command,
                 std::function<void(bool reached, const QJsonObject &reply)> done);
};
