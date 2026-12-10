#include "singleinstance.h"

#include <unistd.h>

#include <QCryptographicHash>
#include <QDir>
#include <QLocalSocket>

namespace {
// How long a second `berth open` waits for the first to answer.
constexpr int HandOffTimeoutMs = 2000;
}  // namespace

SingleInstance::SingleInstance(QString name, QObject *parent) : QObject(parent), m_name(std::move(name))
{
    connect(&m_server, &QLocalServer::newConnection, this, [this] {
        while (QLocalSocket *socket = m_server.nextPendingConnection()) {
            connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            // One line: "raise" and the activation token, if any.
            connect(socket, &QLocalSocket::readyRead, this, [this, socket] {
                if (!socket->canReadLine())
                    return;
                const QString line = QString::fromUtf8(socket->readLine()).trimmed();
                if (line == QLatin1String("raise") || line.startsWith(QLatin1String("raise ")))
                    emit raiseRequested(line.mid(6).trimmed());
                socket->write("ok\n");
                socket->flush();
                socket->disconnectFromServer();
            });
        }
    });
}

QString SingleInstance::defaultName()
{
    return nameFor(qEnvironmentVariable("XDG_RUNTIME_DIR"), qEnvironmentVariable("BERTH_STREAMDOCK"),
                   qEnvironmentVariable("BERTH_SETS_ROOT"));
}

QString SingleInstance::nameFor(const QString &runtimeDir, const QString &streamdock, const QString &setsRoot)
{
    QString name = QStringLiteral("berth-%1").arg(getuid());
    if (!streamdock.isEmpty() || !setsRoot.isEmpty()) {
        const QByteArray which = (streamdock + QLatin1Char('\n') + setsRoot).toUtf8();
        name += QLatin1Char('-')
                + QString::fromLatin1(QCryptographicHash::hash(which, QCryptographicHash::Sha256).toHex().left(12));
    }
    if (runtimeDir.isEmpty() || !QDir::isAbsolutePath(runtimeDir))
        return name;
    return QDir(runtimeDir).filePath(name);
}

bool SingleInstance::handOff(const QString &activationToken)
{
    QLocalSocket socket;
    socket.connectToServer(m_name);
    if (!socket.waitForConnected(HandOffTimeoutMs))
        return false;
    QByteArray line = "raise";
    if (!activationToken.isEmpty())
        line += ' ' + activationToken.toUtf8();
    socket.write(line + '\n');
    if (!socket.waitForBytesWritten(HandOffTimeoutMs))
        return false;
    // Taken once the first one answers; a socket nobody serves fails here.
    return socket.waitForReadyRead(HandOffTimeoutMs) && socket.readLine().trimmed() == "ok";
}

bool SingleInstance::listen()
{
    // Only this user may connect.
    m_server.setSocketOptions(QLocalServer::UserAccessOption);
    if (m_server.listen(m_name))
        return true;
    if (m_server.serverError() != QAbstractSocket::AddressInUseError)
        return false;
    // Taken: by an instance that started meanwhile (it answers), or a
    // socket file left by one that crashed (nobody answers), cleared.
    QLocalSocket probe;
    probe.connectToServer(m_name);
    if (probe.waitForConnected(500))
        return false;
    QLocalServer::removeServer(m_name);
    return m_server.listen(m_name);
}
