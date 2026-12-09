#include "bindings.h"

#include <QDebug>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeySequence>
#include <QSet>
#include <QStandardPaths>

namespace {

QJsonObject readBindings(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (QFileInfo::exists(path))
            qWarning().noquote() << path + ":" << file.errorString();
        return {};
    }
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(file.readAll(), &error);
    if (!document.isObject()) {
        qWarning().noquote() << path + ":" << (error.error ? error.errorString() : QStringLiteral("Expected a JSON object"));
        return {};
    }
    return document.object();
}

QJsonObject section(const QJsonObject &bindings, const QString &name, const QString &path) {
    const auto value = bindings.value(name);
    if (!value.isUndefined() && !value.isObject())
        qWarning().noquote() << path + ": Expected a JSON object for" << name;
    return value.toObject();
}

QJsonObject keyBindings(const QJsonObject &defaults, const QJsonObject &overrides, const QString &path) {
    QJsonObject keys = defaults;
    for (auto it = overrides.begin(); it != overrides.end(); ++it) {
        QJsonArray parsed;
        bool valid = defaults.contains(it.key()) && it.value().isArray();
        for (const auto &value : it.value().toArray()) {
            const auto key = QKeySequence::fromString(value.toString(), QKeySequence::PortableText);
            if (key.count() != 1 || key[0].key() == Qt::Key_unknown || key[0].key() == 0) {
                valid = false;
                break;
            }
            const auto name = key.toString(QKeySequence::PortableText);
            if (!parsed.contains(name))
                parsed.append(name);
        }
        if (valid)
            keys.insert(it.key(), parsed);
        else
            qWarning().noquote() << path + ": Invalid key binding for" << it.key();
    }

    // Qt drops ambiguous shortcuts. Validate the whole map so exchanging
    // two shortcuts or moving a default to another action works.
    QHash<QString, QString> owners;
    for (auto it = keys.begin(); it != keys.end(); ++it) {
        for (const auto &key : it.value().toArray()) {
            const QString name = key.toString();
            if (owners.contains(name)) {
                qWarning().noquote() << path + ":" << name << "is bound to both" << owners.value(name)
                                     << "and" << it.key() << "- using default keys";
                return defaults;
            }
            owners.insert(name, it.key());
        }
    }
    return keys;
}

QJsonObject mouseBindings(const QJsonObject &defaults, const QJsonObject &overrides, const QString &path) {
    const QSet<QString> clicks = {"none", "playPause", "fullscreen", "previousFile", "nextFile"};
    const QSet<QString> wheels = {"none", "zoom", "volume", "files"};
    QJsonObject mouse = defaults;
    for (auto it = overrides.begin(); it != overrides.end(); ++it) {
        const auto &actions = it.key().endsWith("Wheel") ? wheels : clicks;
        if (mouse.contains(it.key()) && actions.contains(it.value().toString()))
            mouse.insert(it.key(), it.value());
        else
            qWarning().noquote() << path + ": Invalid mouse binding for" << it.key();
    }
    return mouse;
}

}  // namespace

QString bindingsPath() {
    return QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation) + "/bindings.json";
}

QVariantMap loadBindings(const QString &path) {
    const auto defaults = readBindings(":/bindings.json");
    const auto overrides = readBindings(path);
    return {
        {"keys", keyBindings(defaults.value("keys").toObject(), section(overrides, "keys", path), path).toVariantMap()},
        {"mouse", mouseBindings(defaults.value("mouse").toObject(), section(overrides, "mouse", path), path).toVariantMap()}
    };
}
