#include "reuse.h"

#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QLocalSocket>
#include <QLockFile>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QtEndian>
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <memory>

#ifdef Q_OS_UNIX
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace {

enum class SendStatus { Sent, NoServer, PeerClosed, Failed };

bool ensurePrivateDirectory(const QString &directory) {
    if (directory.isEmpty())
        return false;
#ifdef Q_OS_UNIX
    const QByteArray encoded = QFile::encodeName(directory);
    if (::mkdir(encoded.constData(), 0700) != 0 && errno != EEXIST)
        return false;
    struct stat st{};
    if (::lstat(encoded.constData(), &st) != 0)
        return false;
    return S_ISDIR(st.st_mode) && st.st_uid == ::geteuid() && (st.st_mode & 0777) == 0700;
#else
    return QDir().mkpath(directory);
#endif
}

bool isOwnedSocketFile(const QString &path) {
#ifdef Q_OS_UNIX
    const QByteArray encoded = QFile::encodeName(path);
    struct stat st{};
    return ::lstat(encoded.constData(), &st) == 0 && S_ISSOCK(st.st_mode) && st.st_uid == ::geteuid();
#else
    return QFileInfo::exists(path);
#endif
}

bool isAbsentOrOwnedSocket(const QString &path) {
#ifdef Q_OS_UNIX
    const QByteArray encoded = QFile::encodeName(path);
    struct stat st{};
    if (::lstat(encoded.constData(), &st) != 0)
        return errno == ENOENT;
    return S_ISSOCK(st.st_mode) && st.st_uid == ::geteuid();
#else
    Q_UNUSED(path);
    return true;
#endif
}

#ifdef Q_OS_UNIX
// Binds and listens without replacing any preexisting file or symlink at path.
int bindListeningSocket(const QString &path, int backlog) {
    const QByteArray encoded = QFile::encodeName(path);
    if (encoded.isEmpty() || encoded.size() >= qsizetype(sizeof(sockaddr_un::sun_path)))
        return -1;

    int flags = SOCK_STREAM;
#ifdef SOCK_CLOEXEC
    flags |= SOCK_CLOEXEC;
#endif
    const int fd = ::socket(AF_UNIX, flags, 0);
    if (fd < 0)
        return -1;
#ifndef SOCK_CLOEXEC
    ::fcntl(fd, F_SETFD, FD_CLOEXEC);
#endif

    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, encoded.constData(), size_t(encoded.size()));

    if (::bind(fd, reinterpret_cast<const sockaddr *>(&addr), sizeof(addr)) != 0) {
        ::close(fd);
        return -1;
    }
    if (::chmod(encoded.constData(), 0700) != 0 || ::listen(fd, backlog) != 0) {
        ::close(fd);
        ::unlink(encoded.constData());
        return -1;
    }
    return fd;
}
#endif

bool fitsSocketPath(const QString &path) {
#ifdef Q_OS_UNIX
    const QByteArray encoded = QFile::encodeName(path);
    return !encoded.isEmpty() && encoded.size() < qsizetype(sizeof(sockaddr_un::sun_path));
#else
    return !path.isEmpty();
#endif
}

bool sameUserPeer(const QLocalSocket &socket) {
#ifdef Q_OS_LINUX
    const qintptr fd = socket.socketDescriptor();
    if (fd < 0)
        return false;
    ucred cred{};
    socklen_t length = sizeof(cred);
    if (::getsockopt(int(fd), SOL_SOCKET, SO_PEERCRED, &cred, &length) != 0 || length != sizeof(cred))
        return false;
    return cred.uid == ::geteuid();
#else
    Q_UNUSED(socket);
    return true;
#endif
}

QByteArray encodeRequest(const QStringList &files) {
    if (files.size() > WindowReuse::maxFiles)
        return {};
    const QByteArray payload = QJsonDocument(QJsonObject{{QStringLiteral("v"), 1},
                                                         {QStringLiteral("files"), QJsonArray::fromStringList(files)}})
                                   .toJson(QJsonDocument::Compact);
    if (payload.isEmpty() || payload.size() > WindowReuse::maxPayloadBytes)
        return {};
    QByteArray frame(4 + payload.size(), Qt::Uninitialized);
    qToBigEndian<quint32>(quint32(payload.size()), reinterpret_cast<uchar *>(frame.data()));
    std::copy(payload.cbegin(), payload.cend(), frame.begin() + 4);
    return frame;
}

bool decodeRequest(const QByteArray &payload, QStringList *files) {
    QJsonParseError error;
    const QJsonDocument doc = QJsonDocument::fromJson(payload, &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject())
        return false;
    const QJsonObject object = doc.object();
    const QJsonValue version = object.value(QStringLiteral("v"));
    if (!version.isDouble() || version.toInt(-1) != 1 || version.toDouble() != 1.0)
        return false;
    const QJsonValue listValue = object.value(QStringLiteral("files"));
    if (!listValue.isArray())
        return false;
    const QJsonArray array = listValue.toArray();
    if (array.size() > WindowReuse::maxFiles)
        return false;
    QStringList parsed;
    parsed.reserve(array.size());
    for (const QJsonValue &entry : array) {
        if (!entry.isString())
            return false;
        parsed << entry.toString();
    }
    *files = std::move(parsed);
    return true;
}

SendStatus sendRequest(const QString &socketPath, const QByteArray &frame, int timeoutMs) {
    QLocalSocket socket;
    socket.connectToServer(socketPath, QIODevice::ReadWrite);
    const int connectWait = std::min(timeoutMs, WindowReuse::connectTimeoutMs);
    if (!socket.waitForConnected(connectWait)) {
        const auto err = socket.error();
        if (err == QLocalSocket::ServerNotFoundError || err == QLocalSocket::ConnectionRefusedError)
            return SendStatus::NoServer;
        return SendStatus::Failed;
    }
    if (!sameUserPeer(socket)) {
        socket.abort();
        return SendStatus::Failed;
    }

    QElapsedTimer timer;
    timer.start();
    if (socket.write(frame) != frame.size()) {
        const auto err = socket.error();
        socket.abort();
        return err == QLocalSocket::PeerClosedError ? SendStatus::PeerClosed : SendStatus::Failed;
    }
    while (socket.bytesToWrite() > 0) {
        const int remaining = timeoutMs - int(timer.elapsed());
        if (remaining <= 0 || !socket.waitForBytesWritten(remaining)) {
            const auto err = socket.error();
            socket.abort();
            return err == QLocalSocket::PeerClosedError ? SendStatus::PeerClosed : SendStatus::Failed;
        }
    }

    QByteArray reply;
    while (reply.size() < 3) {
        if (socket.bytesAvailable() > 0) {
            reply.append(socket.read(8 - reply.size()));
            continue;
        }
        const int remaining = timeoutMs - int(timer.elapsed());
        if (remaining <= 0 || !socket.waitForReadyRead(remaining))
            break;
    }
    if (socket.bytesAvailable() > 0 && reply.size() < 8)
        reply.append(socket.read(8 - reply.size()));
    const auto err = socket.error();
    socket.disconnectFromServer();
    if (reply == "OK\n")
        return SendStatus::Sent;
    if (reply.isEmpty() && err == QLocalSocket::PeerClosedError)
        return SendStatus::PeerClosed;
    return SendStatus::Failed;
}

QString taggedSocket(const char *prefix, const QByteArray &value) {
    const QByteArray tag =
        QCryptographicHash::hash(QByteArray(prefix) + ':' + value, QCryptographicHash::Sha256).toHex().left(12);
    return QStringLiteral("%1-%2.sock").arg(QLatin1String(prefix), QString::fromLatin1(tag));
}

}  // namespace

LaunchArguments parseLaunchArguments(const QStringList &arguments) {
    LaunchArguments result;
    bool options = true;
    bool commandHandled = false;
    for (const QString &arg : arguments) {
        if (options && arg == QLatin1String("--")) {
            options = false;
            commandHandled = true;
            continue;
        }
        if (options && arg == QLatin1String("--reuse-window")) {
            result.reuseWindow = true;
            continue;
        }
        if (!commandHandled) {
            commandHandled = true;
            if (arg == QLatin1String("open"))
                continue;
        }
        result.files << arg;
    }
    return result;
}

QStringList normalizeOpenPaths(const QStringList &arguments, const QString &workingDirectory) {
    const QDir base(workingDirectory);
    QStringList normalized;
    normalized.reserve(arguments.size());
    for (const QString &argument : arguments) {
        const QUrl url = QUrl::fromUserInput(argument, workingDirectory, QUrl::AssumeLocalFile);
        if (url.isLocalFile()) {
            const QString local = url.toLocalFile();
            const QString absolute = QDir::isAbsolutePath(local) ? local : base.absoluteFilePath(local);
            normalized << QDir::cleanPath(absolute);
        } else {
            normalized << argument;
        }
    }
    return normalized;
}

QString defaultReuseSocketPath() {
    return defaultReuseSocketPath(QGuiApplication::platformName(), qgetenv("WAYLAND_DISPLAY"), qgetenv("DISPLAY"));
}

QString defaultReuseSocketPath(const QString &platformName, const QByteArray &waylandDisplay,
                               const QByteArray &x11Display) {
    const QString runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (runtime.isEmpty())
        return {};
    QString fileName = QStringLiteral("window.sock");
    if (platformName.startsWith(QLatin1String("wayland"))) {
        fileName = !waylandDisplay.isEmpty() ? taggedSocket("w", waylandDisplay)
                                             : taggedSocket("p", platformName.toUtf8());
    } else if (platformName == QLatin1String("xcb")) {
        fileName = !x11Display.isEmpty() ? taggedSocket("x", x11Display) : taggedSocket("p", platformName.toUtf8());
    } else if (!platformName.isEmpty()) {
        fileName = taggedSocket("p", platformName.toUtf8());
    } else if (!waylandDisplay.isEmpty()) {
        fileName = taggedSocket("w", waylandDisplay);
    } else if (!x11Display.isEmpty()) {
        fileName = taggedSocket("x", x11Display);
    }
    return QDir(runtime).filePath(QStringLiteral("omaview/") + fileName);
}

WindowReuse::WindowReuse(QString socketPath, int ioTimeoutMs, QObject *parent)
    : QObject(parent), m_socketPath(std::move(socketPath)), m_ioTimeoutMs(std::max(100, ioTimeoutMs)) {
    connect(&m_server, &QLocalServer::newConnection, this, &WindowReuse::onNewConnection);
}

WindowReuse::~WindowReuse() {
    stop();
}

WindowReuse::Result WindowReuse::activate(const QStringList &normalizedFiles) {
    if (m_server.isListening())
        return Result::Primary;
    if (m_socketPath.isEmpty())
        m_socketPath = defaultReuseSocketPath();
    if (!fitsSocketPath(m_socketPath))
        return Result::Fallback;
    if (!ensurePrivateDirectory(QFileInfo(m_socketPath).absolutePath()))
        return Result::Fallback;
    if (!isAbsentOrOwnedSocket(m_socketPath))
        return Result::Fallback;

    const QByteArray frame = encodeRequest(normalizedFiles);
    if (frame.isEmpty())
        return Result::Fallback;

    const SendStatus fast = sendRequest(m_socketPath, frame, m_ioTimeoutMs);
    if (fast == SendStatus::Sent)
        return Result::Dispatched;
    if (fast == SendStatus::Failed)
        return Result::Fallback;

    QLockFile lock(m_socketPath + QStringLiteral(".lock"));
    lock.setStaleLockTime(5000);
    if (!lock.tryLock(std::min(m_ioTimeoutMs, lockTimeoutMs)))
        return Result::Fallback;

    if (!isAbsentOrOwnedSocket(m_socketPath))
        return Result::Fallback;

    // Re-check under the lock so concurrent launches serialize cleanly without racing.
    const SendStatus recheck = sendRequest(m_socketPath, frame, m_ioTimeoutMs);
    if (recheck == SendStatus::Sent)
        return Result::Dispatched;
    if (recheck != SendStatus::NoServer)
        return Result::Fallback;

    if (!isAbsentOrOwnedSocket(m_socketPath))
        return Result::Fallback;

    // Only unlink an existing entry confirmed dead (NoServer) and owned by this user.
    if (isOwnedSocketFile(m_socketPath)) {
#ifdef Q_OS_UNIX
        if (::unlink(QFile::encodeName(m_socketPath).constData()) != 0 && errno != ENOENT)
            return Result::Fallback;
#else
        QLocalServer::removeServer(m_socketPath);
#endif
    }

    m_server.setMaxPendingConnections(maxActiveClients);
#ifdef Q_OS_UNIX
    const int fd = bindListeningSocket(m_socketPath, maxActiveClients);
    if (fd < 0)
        return Result::Fallback;
    if (!m_server.listen(qintptr(fd))) {
        ::close(fd);
        if (isOwnedSocketFile(m_socketPath))
            ::unlink(QFile::encodeName(m_socketPath).constData());
        return Result::Fallback;
    }
    m_ownsSocket = true;
    return Result::Primary;
#else
    m_server.setSocketOptions(QLocalServer::UserAccessOption);
    return m_server.listen(m_socketPath) ? Result::Primary : Result::Fallback;
#endif
}

void WindowReuse::stop() {
#ifdef Q_OS_UNIX
    if (m_ownsSocket) {
        m_ownsSocket = false;
        if (isOwnedSocketFile(m_socketPath))
            ::unlink(QFile::encodeName(m_socketPath).constData());
    }
#endif
    if (m_server.isListening())
        m_server.close();
    const auto clients = m_clients;
    m_clients.clear();
    for (QLocalSocket *client : clients) {
        client->disconnect(this);
        client->abort();
        client->deleteLater();
    }
}

void WindowReuse::onNewConnection() {
    while (m_server.hasPendingConnections()) {
        QLocalSocket *client = m_server.nextPendingConnection();
        if (!client)
            continue;
        if (m_clients.size() >= maxActiveClients || !sameUserPeer(*client)) {
            client->abort();
            client->deleteLater();
            continue;
        }
        m_clients.insert(client);
        client->setParent(this);
        client->setReadBufferSize(4 + maxPayloadBytes);

        struct State {
            QByteArray buffer;
            bool finished = false;
        };
        auto state = std::make_shared<State>();
        auto *timer = new QTimer(client);
        timer->setSingleShot(true);
        timer->setInterval(m_ioTimeoutMs);

        connect(client, &QObject::destroyed, this, [this, client] { m_clients.remove(client); });
        connect(client, &QLocalSocket::disconnected, client, &QObject::deleteLater);
        connect(client, &QLocalSocket::errorOccurred, client, [client](QLocalSocket::LocalSocketError error) {
            if (error != QLocalSocket::PeerClosedError)
                client->abort();
            client->deleteLater();
        });
        connect(timer, &QTimer::timeout, client, [client] {
            client->abort();
            client->deleteLater();
        });

        auto handleReadyRead = [this, client, state, timer] {
            if (state->finished)
                return;
            auto reject = [&] {
                state->finished = true;
                timer->stop();
                client->abort();
                client->deleteLater();
            };

            if (state->buffer.size() < 4)
                state->buffer.append(client->read(4 - state->buffer.size()));
            if (state->buffer.size() < 4)
                return;

            const quint32 payloadSize =
                qFromBigEndian<quint32>(reinterpret_cast<const uchar *>(state->buffer.constData()));
            if (payloadSize == 0 || payloadSize > maxPayloadBytes) {
                reject();
                return;
            }

            const qint64 expected = 4 + qint64(payloadSize);
            const qint64 remaining = expected - state->buffer.size();
            if (remaining > 0)
                state->buffer.append(client->read(remaining));
            if (state->buffer.size() < expected)
                return;
            if (client->bytesAvailable() > 0) {
                reject();
                return;
            }

            state->finished = true;
            timer->stop();

            QStringList files;
            if (!decodeRequest(state->buffer.mid(4, qsizetype(payloadSize)), &files)) {
                client->write("ERR\n");
                client->flush();
                client->disconnectFromServer();
                QTimer::singleShot(200, client, &QLocalSocket::abort);
                return;
            }

            client->write("OK\n");
            client->flush();
            client->disconnectFromServer();
            QTimer::singleShot(200, client, &QLocalSocket::abort);
            emit openRequested(files);
        };

        connect(client, &QLocalSocket::readyRead, this, handleReadyRead);
        timer->start();
        if (client->bytesAvailable() > 0)
            handleReadyRead();
    }
}
