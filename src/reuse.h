#pragma once

#include <QDir>
#include <QLocalServer>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>

class QLocalSocket;

struct LaunchArguments {
    bool reuseWindow = false;
    QStringList files;
};

// Parses viewer arguments (after argv[0]), preserving `open`, `--reuse-window`,
// and `--` option termination without rejecting filenames starting with `-`.
LaunchArguments parseLaunchArguments(const QStringList &arguments);

// Resolves local paths and file:// URLs against the caller's working directory
// so an existing window interprets them the same way the caller did.
QStringList normalizeOpenPaths(const QStringList &arguments, const QString &workingDirectory = QDir::currentPath());

// Private per-user, per-display Unix socket path under the runtime directory.
QString defaultReuseSocketPath();
QString defaultReuseSocketPath(const QString &platformName, const QByteArray &waylandDisplay,
                               const QByteArray &x11Display);

// Opt-in local dispatch to reuse an existing viewer window for the same user.
// Never touches the socket until activate() is called.
class WindowReuse : public QObject {
    Q_OBJECT

public:
    static constexpr qint64 maxPayloadBytes = 256 * 1024;
    static constexpr int maxFiles = 4096;
    static constexpr int maxActiveClients = 16;
    static constexpr int connectTimeoutMs = 500;
    static constexpr int defaultIoTimeoutMs = 2500;
    static constexpr int lockTimeoutMs = 1000;

    enum class Result {
        Dispatched,
        Primary,
        Fallback,
    };

    explicit WindowReuse(QString socketPath = {}, int ioTimeoutMs = defaultIoTimeoutMs, QObject *parent = nullptr);
    ~WindowReuse() override;

    Result activate(const QStringList &normalizedFiles);
    void stop();

    bool isListening() const { return m_server.isListening(); }

signals:
    void openRequested(const QStringList &files);

private:
    void onNewConnection();

    QString m_socketPath;
    int m_ioTimeoutMs = defaultIoTimeoutMs;
    QLocalServer m_server;
#ifdef Q_OS_UNIX
    bool m_ownsSocket = false;
#endif
    QSet<QLocalSocket *> m_clients;
};
