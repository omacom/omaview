#include "picture.h"

#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImageReader>
#include <QPixelFormat>
#include <QTransform>

namespace picture {

namespace {

QString formatName(const QByteArray &format) {
    static const QHash<QByteArray, QString> names{
        {"jpeg", "JPEG"}, {"jpg", "JPEG"}, {"png", "PNG"}, {"webp", "WebP"}, {"gif", "GIF"}, {"bmp", "BMP"},
        {"tiff", "TIFF"}, {"tif", "TIFF"}, {"svg", "SVG"}, {"svgz", "SVG"}, {"heic", "HEIF"}, {"heif", "HEIF"},
        {"avif", "AVIF"}, {"jxl", "JPEG XL"}, {"ico", "ICO"}, {"icns", "ICNS"}, {"tga", "TGA"},
    };
    return names.value(format.toLower(), QString::fromLatin1(format).toUpper());
}

struct PngMeta {
    QColor background;
    bool transparent = false;
};

int scalePngSample(quint16 sample, int bitDepth) {
    const quint32 max = (quint32(1) << bitDepth) - 1;
    if (sample > max)
        return -1;
    return int((quint32(sample) * 255 + max / 2) / max);
}

bool validPngDepth(int colorType, int bitDepth) {
    switch (colorType) {
    case 0: return bitDepth == 1 || bitDepth == 2 || bitDepth == 4 || bitDepth == 8 || bitDepth == 16;
    case 2:
    case 4:
    case 6: return bitDepth == 8 || bitDepth == 16;
    case 3: return bitDepth == 1 || bitDepth == 2 || bitDepth == 4 || bitDepth == 8;
    default: return false;
    }
}

// Walks PNG chunks before IDAT/IEND to read the optional bKGD author
// background (and tRNS transparency) without decoding pixel data.
PngMeta readPngMeta(const QString &path) {
    PngMeta meta;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return meta;
    const qint64 end = file.size();
    if (end < 8 || file.read(8) != QByteArray("\x89PNG\r\n\x1a\n", 8))
        return meta;

    auto u16be = [](const QByteArray &bytes, int offset) -> quint16 {
        return quint16(uchar(bytes[offset]) << 8 | uchar(bytes[offset + 1]));
    };

    bool haveHeader = false;
    bool haveBackground = false;
    int bitDepth = 0;
    int colorType = -1;
    QByteArray palette;

    qint64 at = 8;
    while (at <= end - 12 && file.seek(at)) {
        const QByteArray header = file.read(8);
        if (header.size() < 8)
            break;
        const auto *p = reinterpret_cast<const uchar *>(header.constData());
        const quint32 length = quint32(p[0]) << 24 | quint32(p[1]) << 16 | quint32(p[2]) << 8 | p[3];
        if (length > 0x7FFFFFFFu || qint64(length) > end - at - 12)
            break;
        const QByteArray type = header.mid(4, 4);

        if (!haveHeader) {
            if (type != "IHDR" || length != 13)
                return {};
            const QByteArray data = file.read(13);
            if (data.size() < 13)
                return {};
            bitDepth = uchar(data[8]);
            colorType = uchar(data[9]);
            if (!validPngDepth(colorType, bitDepth))
                return {};
            haveHeader = true;
        } else if (type == "IHDR") {
            return {};
        } else if (type == "PLTE") {
            if (colorType == 3) {
                if (length < 3 || length > 768 || length % 3 != 0)
                    return {};
                palette = file.read(length);
                if (palette.size() != qint64(length))
                    return {};
            }
        } else if (type == "tRNS") {
            if ((colorType == 0 && length == 2) || (colorType == 2 && length == 6)) {
                meta.transparent = true;
            } else if (colorType == 3 && length >= 1 && length <= 256) {
                const QByteArray alpha = file.read(length);
                for (char byte : alpha) {
                    if (uchar(byte) < 255) {
                        meta.transparent = true;
                        break;
                    }
                }
            }
        } else if (type == "bKGD") {
            if (haveBackground) {
                meta.background = QColor();
            } else {
                haveBackground = true;
                if (colorType == 0 || colorType == 4) {
                    if (length == 2) {
                        const QByteArray data = file.read(2);
                        if (data.size() == 2) {
                            const int gray = scalePngSample(u16be(data, 0), bitDepth);
                            if (gray >= 0)
                                meta.background = QColor(gray, gray, gray);
                        }
                    }
                } else if (colorType == 2 || colorType == 6) {
                    if (length == 6) {
                        const QByteArray data = file.read(6);
                        if (data.size() == 6) {
                            const int r = scalePngSample(u16be(data, 0), bitDepth);
                            const int g = scalePngSample(u16be(data, 2), bitDepth);
                            const int b = scalePngSample(u16be(data, 4), bitDepth);
                            if (r >= 0 && g >= 0 && b >= 0)
                                meta.background = QColor(r, g, b);
                        }
                    }
                } else if (colorType == 3) {
                    if (length == 1) {
                        const QByteArray data = file.read(1);
                        if (data.size() == 1) {
                            const int offset = int(uchar(data[0])) * 3;
                            if (offset + 2 < palette.size())
                                meta.background = QColor(uchar(palette[offset]), uchar(palette[offset + 1]),
                                                         uchar(palette[offset + 2]));
                        }
                    }
                }
            }
        } else if (type == "IDAT" || type == "IEND") {
            break;
        }
        at += 12 + qint64(length);
    }
    return meta;
}

}  // namespace

QJsonObject Info::toJson() const {
    QJsonObject object{{"type", "picture"},  {"format", format},           {"width", size.width()},
                       {"height", size.height()}, {"size", bytes},        {"frames", frames},
                       {"animated", animated},   {"transparent", transparent}};
    if (exif.taken.isValid())
        object.insert("taken", exif.taken.toString(Qt::ISODate));
    if (!exif.camera().isEmpty())
        object.insert("camera", exif.camera());
    if (!exif.lens.isEmpty())
        object.insert("lens", exif.lens);
    if (exif.exposure > 0)
        object.insert("exposure", exif.exposure);
    if (exif.aperture > 0)
        object.insert("aperture", exif.aperture);
    if (exif.iso > 0)
        object.insert("iso", exif.iso);
    if (exif.focalLength > 0)
        object.insert("focalLength", exif.focalLength);
    return object;
}

Info read(const QString &path) {
    Info info;
    const QFileInfo file(path);
    info.bytes = file.size();
    QImageReader reader(path);
    reader.setAutoTransform(true);
    if (!reader.canRead()) {
        // The window says it in its own, translated words; this is for the
        // command line, which stays English.
        info.error = QStringLiteral("Not a picture format Omaview can read: ") + file.fileName();
        return info;
    }
    info.format = formatName(reader.format());
    info.vector = reader.format().startsWith("svg");
    QSize size = reader.size();
    if (reader.transformation() & QImageIOHandler::TransformationRotate90)
        size.transpose();
    info.size = size;
    info.frames = std::max(1, reader.imageCount());
    info.animated = reader.supportsAnimation() && info.frames > 1;
    const QImage::Format pixels = reader.imageFormat();
    info.transparent = info.vector
                       || (pixels != QImage::Format_Invalid
                           && QImage::toPixelFormat(pixels).alphaUsage() == QPixelFormat::UsesAlpha);
    if (info.format == "PNG") {
        const PngMeta png = readPngMeta(path);
        info.background = png.background;
        info.transparent = info.transparent || png.transparent;
    }
    info.exif = exif::read(path);
    return info;
}

QImage load(const QString &path, int rotation, QString *error) {
    QImageReader reader(path);
    reader.setAutoTransform(true);
    QImage image = reader.read();
    if (image.isNull()) {
        if (error)
            *error = reader.errorString();
        return image;
    }
    if (rotation % 360 != 0)
        image = image.transformed(QTransform().rotate(rotation));
    return image;
}

}  // namespace picture
