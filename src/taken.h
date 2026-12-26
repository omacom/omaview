#pragma once

#include <QHash>
#include <QString>

// When each picture was taken, for the grid's month/year header. EXIF
// DateTimeOriginal when the file has it, otherwise the file's mtime. Answers
// live in memory and under ~/.cache/omaview/taken.json so scrolling the same
// folder doesn't open every JPEG again.
class TakenDates {
public:
    // Tests pass a temp file; the default is the cache path above.
    explicit TakenDates(const QString &path = {});

    static constexpr int keep = 8000;

    // "November 2024" in the desktop's language, or empty when the path is gone.
    QString monthYear(const QString &file);
    // Writes any new answers now; the grid also flushes after a batch of misses.
    void flush();

private:
    struct Entry {
        QString day; // "yyyy-MM-dd", or "-" when looked up and empty
        qint64 at = 0;
    };

    void load();
    void save();
    QString resolve(const QString &file) const;

    QString m_path;
    QHash<QString, Entry> m_dates;
    bool m_loaded = false;
    int m_dirty = 0;
};
