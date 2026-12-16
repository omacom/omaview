#include "taken.h"

#include "exif.h"
#include "playlist.h"
#include "positions.h"

#include <QDate>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QSaveFile>
#include <QStandardPaths>
#include <algorithm>
#include <vector>

TakenDates::TakenDates(const QString &path)
    : m_path(!path.isEmpty() ? path
                             : QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation)
                                   + "/omaview/taken.json") {}

void TakenDates::load() {
    if (m_loaded)
        return;
    m_loaded = true;
    QFile file(m_path);
    if (!file.open(QIODevice::ReadOnly))
        return;
    const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
    const QJsonObject dates = root.value(QStringLiteral("dates")).toObject();
    m_dates.reserve(dates.size());
    for (auto it = dates.begin(); it != dates.end(); ++it) {
        const QJsonObject entry = it.value().toObject();
        Entry e;
        e.day = entry.value(QStringLiteral("d")).toString();
        e.at = entry.value(QStringLiteral("at")).toInteger();
        if (!e.day.isEmpty())
            m_dates.insert(it.key(), e);
    }
}

void TakenDates::save() {
    if (m_dirty <= 0)
        return;
    QDir().mkpath(QFileInfo(m_path).absolutePath());
    if (m_dates.size() > keep) {
        std::vector<std::pair<qint64, QString>> ages;
        ages.reserve(m_dates.size());
        for (auto it = m_dates.begin(); it != m_dates.end(); ++it)
            ages.emplace_back(it.value().at, it.key());
        std::sort(ages.begin(), ages.end());
        for (std::size_t i = 0; i + keep < ages.size(); ++i)
            m_dates.remove(ages[i].second);
    }
    QJsonObject dates;
    for (auto it = m_dates.begin(); it != m_dates.end(); ++it)
        dates.insert(it.key(), QJsonObject{{QStringLiteral("d"), it.value().day},
                                           {QStringLiteral("at"), it.value().at}});
    QSaveFile out(m_path);
    out.setDirectWriteFallback(false);
    if (!out.open(QIODevice::WriteOnly))
        return;
    out.write(QJsonDocument(QJsonObject{{QStringLiteral("dates"), dates}}).toJson(QJsonDocument::Compact));
    if (out.commit())
        m_dirty = 0;
}

void TakenDates::flush() {
    load();
    save();
}

QString TakenDates::resolve(const QString &file) const {
    if (playlist::picture(file)) {
        const QDateTime taken = exif::read(file).taken;
        if (taken.isValid())
            return taken.date().toString(Qt::ISODate);
    }
    const QDateTime when = QFileInfo(file).lastModified();
    return when.isValid() ? when.date().toString(Qt::ISODate) : QString();
}

QString TakenDates::monthYear(const QString &file) {
    load();
    const QString key = Positions::key(file);
    if (key.isEmpty())
        return {};

    const qint64 now = QDateTime::currentSecsSinceEpoch();
    auto it = m_dates.find(key);
    if (it == m_dates.end()) {
        Entry e;
        e.day = resolve(file);
        if (e.day.isEmpty())
            e.day = QStringLiteral("-");
        e.at = now;
        it = m_dates.insert(key, e);
        if (++m_dirty >= 32)
            save();
    } else if (now - it.value().at > 60) {
        it.value().at = now;
        ++m_dirty;
    }

    const QString &iso = it.value().day;
    if (iso.isEmpty() || iso == QLatin1String("-"))
        return {};
    const QDate day = QDate::fromString(iso, Qt::ISODate);
    if (!day.isValid())
        return {};
    return QLocale().toString(day, QStringLiteral("MMMM yyyy"));
}
