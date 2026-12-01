#include "single_instance.h"

#include <QLocalSocket>
#include <QLoggingCategory>
#include <QThread>
#include <QTimer>

Q_LOGGING_CATEGORY(lc_instance, "sendspin.instance")

namespace {

constexpr qint64 MAX_TOKEN_BYTES = 4096;
constexpr int CLIENT_TIMEOUT_MS = 1000;

}  // namespace

SingleInstance::SingleInstance(const QString& dir, QObject* parent)
    : QObject(parent),
      socket_path_(dir + QStringLiteral("/sendspin.sock")),
      lock_(dir + QStringLiteral("/sendspin.lock")) {
    // Never stale by age: the instance runs for the whole session. QLockFile still drops the lock
    // of a process that died.
    this->lock_.setStaleLockTime(0);
    this->server_.setSocketOptions(QLocalServer::UserAccessOption);
    connect(&this->server_, &QLocalServer::newConnection, this, [this] {
        // The message is whatever was written before the other end closed: its token, or nothing
        while (QLocalSocket* socket = this->server_.nextPendingConnection()) {
            socket->setReadBufferSize(MAX_TOKEN_BYTES + 1);
            QTimer::singleShot(CLIENT_TIMEOUT_MS, socket, &QLocalSocket::abort);
            connect(socket, &QLocalSocket::readyRead, socket, [socket] {
                if (socket->bytesAvailable() > MAX_TOKEN_BYTES) {
                    socket->abort();
                }
            });
            connect(socket, &QLocalSocket::disconnected, this, [this, socket] {
                if (socket->error() != QLocalSocket::ConnectionRefusedError &&
                    socket->bytesAvailable() <= MAX_TOKEN_BYTES) {
                    emit this->secondLaunch(QString::fromLatin1(socket->read(MAX_TOKEN_BYTES)));
                }
                socket->deleteLater();
            });
        }
    });
}

bool SingleInstance::claim(const QByteArray& activation_token, bool notify_existing) {
    if (!this->lock_.tryLock()) {
        if (this->lock_.error() != QLockFile::LockFailedError) {
            qCWarning(lc_instance, "cannot take the instance lock (error %d)",
                      static_cast<int>(this->lock_.error()));
            return false;
        }
        if (notify_existing && !this->ping(activation_token)) {
            qCWarning(lc_instance, "another instance holds the lock but does not answer");
        }
        return false;
    }
    // Holding the lock, so any socket file is a crashed instance's
    QLocalServer::removeServer(this->socket_path_);
    if (!this->server_.listen(this->socket_path_)) {
        qCWarning(lc_instance, "cannot listen for later launches: %s",
                  qPrintable(this->server_.errorString()));
    }
    return true;
}

bool SingleInstance::ping(const QByteArray& activation_token) const {
    // The instance takes the lock a moment before it listens
    for (int attempt = 0; attempt < 20; ++attempt) {
        QLocalSocket socket;
        socket.connectToServer(this->socket_path_);
        if (socket.waitForConnected(100)) {
            socket.write(activation_token);
            socket.disconnectFromServer();
            // Until it is sent: this process exits next
            return socket.state() == QLocalSocket::UnconnectedState ||
                   socket.waitForDisconnected(1000);
        }
        QThread::msleep(100);
    }
    return false;
}
