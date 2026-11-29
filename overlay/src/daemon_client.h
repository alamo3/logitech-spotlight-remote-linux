// Subscribes to spotlightd's control socket and turns its JSON event lines
// into signals. Reconnects on its own when the daemon restarts.
#pragma once

#include <QLocalSocket>
#include <QObject>
#include <QTimer>

class DaemonClient : public QObject {
    Q_OBJECT
public:
    explicit DaemonClient(QObject *parent = nullptr);
    static QString socketPath();

signals:
    void holdStarted(const QString &control);
    void holdEnded(const QString &control);
    void doubleClicked();
    void lost();   // remote offline or daemon gone: any hold in progress is over

private:
    void connectToDaemon();
    void readLines();

    QLocalSocket socket_;
    QTimer retry_;
    bool announcedMissing_ = false;
};
