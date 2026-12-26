#include "picture.h"

#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImageReader>
#include <QPixelFormat>
#include <QTransform>
#include <QtEndian>
#include <cmath>
#include <cstring>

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
    if (const QColorSpace cicp = pngCicpColorSpace(path); cicp.isValid())
        image.setColorSpace(cicp);
    if (rotation % 360 != 0)
        image = image.transformed(QTransform().rotate(rotation));
    return image;
}

QColorSpace pngCicpColorSpace(const QString &path) {
    if (path.isEmpty())
        return {};
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    static constexpr uchar pngSig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    uchar sig[8];
    if (file.read(reinterpret_cast<char *>(sig), 8) != 8 || std::memcmp(sig, pngSig, 8) != 0)
        return {};

    // Walk pre-IDAT chunks (capped against malformed files).
    for (int chunks = 0; chunks < 256; ++chunks) {
        uchar hdr[8];
        if (file.read(reinterpret_cast<char *>(hdr), 8) != 8)
            return {};
        const quint32 len = qFromBigEndian<quint32>(hdr);
        if (std::memcmp(hdr + 4, "IDAT", 4) == 0 || std::memcmp(hdr + 4, "IEND", 4) == 0)
            return {};
        if (std::memcmp(hdr + 4, "cICP", 4) == 0) {
            if (len != 4)
                return {};
            uchar tail[8];
            if (file.read(reinterpret_cast<char *>(tail), 8) != 8)
                return {};
            // Verify IEEE CRC-32 over chunk type ("cICP") + 4 data bytes so a
            // damaged cICP chunk never overrides a valid embedded ICC profile.
            quint32 crc = 0xFFFFFFFFu;
            const auto updateCrc = [&crc](const uchar *bytes, int count) {
                for (int i = 0; i < count; ++i) {
                    crc ^= bytes[i];
                    for (int bit = 0; bit < 8; ++bit)
                        crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
                }
            };
            updateCrc(hdr + 4, 4);
            updateCrc(tail, 4);
            if ((crc ^ 0xFFFFFFFFu) != qFromBigEndian<quint32>(tail + 4))
                return {};
            const uchar *cicp = tail;
            // PNG 3rd Edition only defines full-range RGB (matrix == 0, full_range == 1).
            if (cicp[2] != 0 || cicp[3] != 1)
                return {};

            QColorSpace::TransferFunction tf = QColorSpace::TransferFunction::Custom;
            float gamma = 0.0f;
            switch (cicp[1]) {
            case 1:
            case 6:
            case 14:
            case 15:
                tf = QColorSpace::TransferFunction::Bt2020;
                break;
            case 4:
                tf = QColorSpace::TransferFunction::Gamma;
                gamma = 2.2f;
                break;
            case 5:
                tf = QColorSpace::TransferFunction::Gamma;
                gamma = 2.8f;
                break;
            case 8:
                tf = QColorSpace::TransferFunction::Linear;
                break;
            case 13:
                tf = QColorSpace::TransferFunction::SRgb;
                break;
            case 16:
                tf = QColorSpace::TransferFunction::St2084;
                break;
            case 18:
                tf = QColorSpace::TransferFunction::Hlg;
                break;
            default:
                return {};
            }

            switch (cicp[0]) {
            case 1:
                return QColorSpace(QColorSpace::Primaries::SRgb, tf, gamma);
            case 9:
                return QColorSpace(QColorSpace::Primaries::Bt2020, tf, gamma);
            case 11: {
                // DCI-P3 (SMPTE RP 431-2, D63 white point).
                QColorSpace::PrimaryPoints pts;
                pts.whitePoint = QPointF(0.314, 0.351);
                pts.redPoint = QPointF(0.680, 0.320);
                pts.greenPoint = QPointF(0.265, 0.690);
                pts.bluePoint = QPointF(0.150, 0.060);
                return QColorSpace(pts.whitePoint, pts.redPoint, pts.greenPoint, pts.bluePoint, tf, gamma);
            }
            case 12:
                return QColorSpace(QColorSpace::Primaries::DciP3D65, tf, gamma);
            default:
                return {};
            }
        }
        // Skip chunk payload + 4-byte CRC.
        if (len > (1u << 28) || !file.seek(file.pos() + qint64(len) + 4))
            return {};
    }
    return {};
}

QColorSpace colorSpaceFor(const QImage &image, const QString &path) {
    if (const QColorSpace cicp = pngCicpColorSpace(path); cicp.isValid())
        return cicp;
    return image.colorSpace();
}

bool isWideGamut(const QColorSpace &space) {
    if (!space.isValid())
        return false;
    if (space.colorModel() != QColorSpace::ColorModel::Rgb)
        return false;
    if (space.primaries() == QColorSpace::Primaries::SRgb)
        return false;
    if (space.primaries() == QColorSpace::Primaries::Custom) {
        const auto pts = space.primaryPoints();
        const auto srgb = QColorSpace::PrimaryPoints::fromPrimaries(QColorSpace::Primaries::SRgb);
        if (pts.isValid()) {
            const auto near = [](QPointF a, QPointF b) {
                return std::abs(a.x() - b.x()) < 0.005 && std::abs(a.y() - b.y()) < 0.005;
            };
            if (near(pts.whitePoint, srgb.whitePoint) && near(pts.redPoint, srgb.redPoint)
                && near(pts.greenPoint, srgb.greenPoint) && near(pts.bluePoint, srgb.bluePoint))
                return false;
        }
    }
    return true;
}

QImage toDisplayColorSpace(QImage image, const QString &path, const QColorSpace &target, QColorSpace *sourceSpace) {
    if (image.isNull())
        return image;
    QColorSpace source = colorSpaceFor(image, path);
    if (sourceSpace)
        *sourceSpace = source;
    if (!source.isValid())
        source = QColorSpace::SRgb;
    if (image.colorSpace() != source)
        image.setColorSpace(source);
    if (!target.isValid() || source == target)
        return image;
    // Ensure indexed and grayscale formats can be color-converted into an RGB target.
    if (image.format() == QImage::Format_Indexed8 || image.format() == QImage::Format_Mono
        || image.format() == QImage::Format_MonoLSB) {
        image = image.convertToFormat(image.hasAlphaChannel() ? QImage::Format_ARGB32 : QImage::Format_RGB32);
    } else if (image.format() == QImage::Format_Grayscale8) {
        image = image.convertToFormat(QImage::Format_RGB32);
    } else if (image.format() == QImage::Format_Grayscale16) {
        image = image.convertToFormat(QImage::Format_RGBX64);
    }
    image.convertToColorSpace(target);
    return image;
}

}  // namespace picture
