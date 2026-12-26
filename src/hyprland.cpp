#include "hyprland.h"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QString>

#include <cmath>
#include <utility>

namespace hyprland {

namespace {

// Sends one request to Hyprland's control socket and returns its answer,
// or nothing when this isn't Hyprland or it doesn't answer in time.
QByteArray request(const QByteArray &message) {
    const QByteArray instance = qgetenv("HYPRLAND_INSTANCE_SIGNATURE");
    const QByteArray runtime = qgetenv("XDG_RUNTIME_DIR");
    if (QGuiApplication::platformName() != QLatin1String("wayland") || instance.isEmpty() || runtime.isEmpty())
        return {};
    QLocalSocket socket;
    socket.connectToServer(QString::fromLocal8Bit(runtime + "/hypr/" + instance + "/.socket.sock"));
    if (!socket.waitForConnected(200))
        return {};
    socket.write(message);
    if (!socket.waitForBytesWritten(200) || !socket.waitForReadyRead(200))
        return {};
    QByteArray answer = socket.readAll();
    // A long answer, like a JSON list, can come in more than one piece.
    while (socket.waitForReadyRead(50))
        answer += socket.readAll();
    return answer;
}

}  // namespace

bool reshape(QSize size) {
    if (size.isEmpty())
        return false;
    const QString window = QStringLiteral("pid:%1").arg(QCoreApplication::applicationPid());
    const QString batch =
        QStringLiteral("[[BATCH]]dispatch hl.dsp.window.resize({ window = \"%1\", x = %2, y = %3 });"
                       "dispatch hl.dsp.window.center({ window = \"%1\" })")
            .arg(window)
            .arg(size.width())
            .arg(size.height());
    return request(batch.toUtf8()).startsWith("ok");
}

QSize focusedMonitor() {
    return focusedMonitor(request("j/monitors"));
}

QSize focusedMonitor(const QByteArray &monitorsJson) {
    const QJsonArray monitors = QJsonDocument::fromJson(monitorsJson).array();
    for (const QJsonValue &value : monitors) {
        const QJsonObject monitor = value.toObject();
        if (!monitor.value(QLatin1String("focused")).toBool())
            continue;
        const double scale = monitor.value(QLatin1String("scale")).toDouble(1);
        double width = monitor.value(QLatin1String("width")).toDouble() / (scale > 0 ? scale : 1);
        double height = monitor.value(QLatin1String("height")).toDouble() / (scale > 0 ? scale : 1);
        // Odd transforms turn the monitor a quarter, so its mode's width is
        // its height on screen.
        if (monitor.value(QLatin1String("transform")).toInt() % 2 == 1)
            std::swap(width, height);
        // Left, top, right, bottom: the bar and anything else kept clear.
        const QJsonArray reserved = monitor.value(QLatin1String("reserved")).toArray();
        if (reserved.size() == 4) {
            width -= reserved.at(0).toDouble() + reserved.at(2).toDouble();
            height -= reserved.at(1).toDouble() + reserved.at(3).toDouble();
        }
        const QSize size(int(std::floor(width)), int(std::floor(height)));
        return size.isEmpty() ? QSize() : size;
    }
    return {};
}

}  // namespace hyprland
