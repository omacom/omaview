#pragma once

#include <QColorSpace>
#include <QImage>
#include <QJsonObject>
#include <QSize>
#include <QString>

#include "exif.h"

// What a picture is, read from its header without decoding it, for the info
// card, the window's size and the command line. The window decodes the
// picture itself, through Qt Quick's Image, off the GUI thread.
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
    exif::Tags exif;

    bool ok() const { return error.isEmpty(); }
    QJsonObject toJson() const;
};

// Reads only the header, but call it off the GUI thread all the same: the
// file may be on a slow disk.
Info read(const QString &path);

// The whole picture as it is shown, turned upright by its EXIF orientation
// and then by a further quarter turns clockwise (90, 180, 270).
QImage load(const QString &path, int rotation = 0, QString *error = nullptr);

// Reads a PNG 3rd Edition cICP chunk (before IDAT) into a QColorSpace, since
// Qt's PNG reader does not parse cICP yet. Returns an invalid QColorSpace for
// non-PNG files or when no supported full-range RGB cICP chunk is present.
QColorSpace pngCicpColorSpace(const QString &path);

// The image's effective color space: PNG cICP when present (per PNG 3rd Ed.
// precedence), otherwise the color space decoded by Qt's image plugin.
QColorSpace colorSpaceFor(const QImage &image, const QString &path);

// True when a valid color space uses primaries wider than sRGB.
bool isWideGamut(const QColorSpace &space);

// Converts a decoded picture to the target display color space, assuming sRGB
// for untagged images and leaving matching images untouched without copying.
QImage toDisplayColorSpace(QImage image, const QString &path, const QColorSpace &target,
                           QColorSpace *sourceSpace = nullptr);

}  // namespace picture
