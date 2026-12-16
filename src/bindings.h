#pragma once

#include <QVariantMap>

// The returned keys and mouse maps are ready to use in QML.
QVariantMap loadBindings(const QString &path);
QString bindingsPath();
