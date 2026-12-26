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

namespace {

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
    if (!socket.waitForBytesWritten(200))
        return {};
    QByteArray reply;
    while (socket.waitForReadyRead(200))
        reply += socket.readAll();
    return reply;
}

}  // namespace

namespace hyprland {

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

QSize monitorArea(const QString &name) {
    return monitorArea(request("j/monitors"), name);
}

QSize monitorArea(const QByteArray &reply, const QString &name) {
    const QJsonArray monitors = QJsonDocument::fromJson(reply).array();
    for (const QJsonValue &value : monitors) {
        const QJsonObject monitor = value.toObject();
        if (name.isEmpty() ? !monitor.value("focused").toBool() : monitor.value("name").toString() != name)
            continue;
        const double scale = monitor.value("scale").toDouble(1);
        if (scale <= 0)
            return {};
        double width = monitor.value("width").toDouble() / scale, height = monitor.value("height").toDouble() / scale;
        if (monitor.value("transform").toInt() % 2 == 1)
            std::swap(width, height);
        const QJsonArray reserved = monitor.value("reserved").toArray();
        if (reserved.size() == 4) {
            width -= reserved.at(0).toDouble() + reserved.at(2).toDouble();
            height -= reserved.at(1).toDouble() + reserved.at(3).toDouble();
        }
        const QSize area(std::floor(width), std::floor(height));
        return area.isEmpty() ? QSize() : area;
    }
    return {};
}

}  // namespace hyprland
