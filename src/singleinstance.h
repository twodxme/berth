#pragma once

#include <QLocalServer>
#include <QObject>

// One Berth window per user: `berth open` while one is already up raises
// that one and exits. The first listens on a local socket named
// `berth-<uid>`; a later one connects, says "raise" (with the launcher's
// activation token, so the compositor lets the window take focus), and
// is done. The command-line commands never get here.
class SingleInstance : public QObject {
    Q_OBJECT

public:
    explicit SingleInstance(QString name = defaultName(), QObject *parent = nullptr);

    // "berth-<uid>".
    static QString defaultName();
    // Ask a running instance to raise its window; true when one took the
    // request (this process should then exit).
    bool handOff(const QString &activationToken = {});
    // Be the running instance. A socket left by one that crashed is
    // cleared first. False when another instance listens already, or it
    // cannot listen at all.
    bool listen();

signals:
    // Another `berth open` asked for the window; `token` is its
    // XDG activation token, or "".
    void raiseRequested(const QString &token);

private:
    QString m_name;
    QLocalServer m_server;
};
