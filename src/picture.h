#pragma once

#include <QImage>
#include <QJsonObject>
#include <QSize>
#include <QString>
#include <atomic>

#include "exif.h"

// What a picture is, read from its header without decoding it, for the info
// card, the window's size and the command line. The window decodes the
// picture itself, through Qt Quick's Image, off the GUI thread; formats Qt's
// image plugins don't handle (HEIC/HEIF, AVIF, JPEG XL without kimageformats)
// fall back to ffprobe/ffmpeg and reach the window through PictureProvider.
namespace picture {

struct Info {
    QString error;      // empty when the picture can be read
    QString format;     // as people know it: "JPEG", "WebP", "HEIF"
    QSize size;         // as shown, the EXIF orientation applied
    qint64 bytes = 0;
    int frames = 1;
    bool animated = false;
    bool transparent = false;
    bool vector = false;
    bool external = false;  // decoded through ffmpeg rather than Qt's plugins
    exif::Tags exif;

    bool ok() const { return error.isEmpty(); }
    QJsonObject toJson() const;
};

// Reads only the header, but call it off the GUI thread all the same: the
// file may be on a slow disk.
Info read(const QString &path, const std::atomic_bool *cancelled = nullptr);

// The whole picture as it is shown, turned upright by its EXIF orientation
// and then by a further quarter turns clockwise (90, 180, 270). When
// coverSize is set, the image is scaled down during decode to cover it;
// lowPriority nices ffmpeg and limits concurrent thumbnail decodes.
QImage load(const QString &path, int rotation = 0, QString *error = nullptr,
            const std::atomic_bool *cancelled = nullptr, const QSize &coverSize = {},
            bool lowPriority = false);

}  // namespace picture
