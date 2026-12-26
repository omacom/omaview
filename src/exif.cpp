#include "exif.h"

#include <QFile>
#include <QHash>
#include <algorithm>
#include <cmath>
#include <limits>

namespace exif {

namespace {

// Every read is checked against the end, since the offsets come from the file.
class Reader {
public:
    explicit Reader(const QByteArray &data) : m_data(data) {
        m_little = data.startsWith("II");
    }
    bool valid() const {
        return m_data.size() >= 8 && (m_data.startsWith("II") || m_data.startsWith("MM")) && u16(2) == 42;
    }
    quint32 size() const { return quint32(m_data.size()); }
    bool fits(quint32 offset, quint32 length) const {
        return offset <= size() && length <= size() - offset;
    }
    quint8 u8(quint32 offset) const {
        return fits(offset, 1) ? quint8(m_data.at(offset)) : 0;
    }
    quint16 u16(quint32 offset) const {
        if (!fits(offset, 2))
            return 0;
        const auto *p = reinterpret_cast<const uchar *>(m_data.constData() + offset);
        return m_little ? quint16(p[0] | p[1] << 8) : quint16(p[0] << 8 | p[1]);
    }
    quint32 u32(quint32 offset) const {
        if (!fits(offset, 4))
            return 0;
        const auto *p = reinterpret_cast<const uchar *>(m_data.constData() + offset);
        return m_little ? quint32(p[0]) | quint32(p[1]) << 8 | quint32(p[2]) << 16 | quint32(p[3]) << 24
                        : quint32(p[0]) << 24 | quint32(p[1]) << 16 | quint32(p[2]) << 8 | quint32(p[3]);
    }
    QByteArray bytes(quint32 offset, quint32 length) const {
        return fits(offset, length) ? m_data.mid(offset, length) : QByteArray();
    }

private:
    const QByteArray &m_data;
    bool m_little = true;
};

struct Entry {
    quint16 type = 0;
    quint32 count = 0;
    quint32 value = 0;  // where the value is: inline in the entry, or the offset it holds
};

int typeSize(quint16 type) {
    switch (type) {
    case 1: case 2: case 6: case 7: return 1;  // BYTE, ASCII, SBYTE, UNDEFINED
    case 3: case 8: return 2;                  // SHORT, SSHORT
    case 4: case 9: case 11: case 13: return 4;  // LONG, SLONG, FLOAT, IFD
    case 5: case 10: case 12: return 8;        // RATIONAL, SRATIONAL, DOUBLE
    }
    return 0;
}

// One IFD's entries by tag; the next IFD is not followed, since the tags
// wanted are all in the first image's and its EXIF one.
QHash<quint16, Entry> entries(const Reader &reader, quint32 offset) {
    QHash<quint16, Entry> found;
    if (!reader.fits(offset, 2))
        return found;
    const quint16 count = reader.u16(offset);
    if (!reader.fits(offset + 2, quint32(count) * 12))
        return found;
    for (quint16 i = 0; i < count; ++i) {
        const quint32 at = offset + 2 + quint32(i) * 12;
        Entry entry;
        entry.type = reader.u16(at + 2);
        entry.count = reader.u32(at + 4);
        const quint64 length = quint64(typeSize(entry.type)) * entry.count;
        entry.value = length <= 4 ? at + 8 : reader.u32(at + 8);
        if (length > 0 && length < 1 << 20 && reader.fits(entry.value, quint32(length)))
            found.insert(reader.u16(at), entry);
    }
    return found;
}

QString text(const Reader &reader, const QHash<quint16, Entry> &ifd, quint16 tag) {
    const Entry entry = ifd.value(tag);
    if (entry.type != 2)
        return {};
    QByteArray bytes = reader.bytes(entry.value, entry.count);
    const int end = bytes.indexOf('\0');
    if (end >= 0)
        bytes.truncate(end);
    return QString::fromUtf8(bytes).trimmed();
}

double number(const Reader &reader, const QHash<quint16, Entry> &ifd, quint16 tag) {
    if (!ifd.contains(tag))
        return 0;
    const Entry entry = ifd.value(tag);
    switch (entry.type) {
    case 3: return reader.u16(entry.value);
    case 4: return reader.u32(entry.value);
    case 5: {
        const quint32 denominator = reader.u32(entry.value + 4);
        return denominator ? double(reader.u32(entry.value)) / denominator : 0;
    }
    case 10: {
        const auto denominator = qint32(reader.u32(entry.value + 4));
        return denominator ? double(qint32(reader.u32(entry.value))) / denominator : 0;
    }
    }
    return 0;
}

std::optional<double> rationalAt(const Reader &reader, quint32 offset, bool isSigned) {
    if (!reader.fits(offset, 8))
        return std::nullopt;
    if (isSigned) {
        const auto denominator = qint32(reader.u32(offset + 4));
        if (denominator == 0)
            return std::nullopt;
        const double value = double(qint32(reader.u32(offset))) / denominator;
        return std::isfinite(value) ? std::optional<double>(value) : std::nullopt;
    }
    const quint32 denominator = reader.u32(offset + 4);
    if (denominator == 0)
        return std::nullopt;
    const double value = double(reader.u32(offset)) / denominator;
    return std::isfinite(value) ? std::optional<double>(value) : std::nullopt;
}

std::optional<quint32> uintValue(const Reader &reader, const QHash<quint16, Entry> &ifd, quint16 tag) {
    if (!ifd.contains(tag))
        return std::nullopt;
    const Entry entry = ifd.value(tag);
    switch (entry.type) {
    case 1: return reader.u8(entry.value);
    case 3: return reader.u16(entry.value);
    case 4: return reader.u32(entry.value);
    }
    return std::nullopt;
}

std::optional<double> gpsCoordinate(const Reader &reader, const QHash<quint16, Entry> &gps,
                                    quint16 refTag, quint16 coordTag,
                                    char positiveRef, char negativeRef, double maxAbs) {
    const QString ref = text(reader, gps, refTag).toUpper();
    if (ref.isEmpty())
        return std::nullopt;
    const QChar direction = ref.at(0);
    if (direction != positiveRef && direction != negativeRef)
        return std::nullopt;
    if (!gps.contains(coordTag))
        return std::nullopt;
    const Entry entry = gps.value(coordTag);
    if ((entry.type != 5 && entry.type != 10) || entry.count < 3)
        return std::nullopt;
    const bool isSigned = entry.type == 10;
    const auto degrees = rationalAt(reader, entry.value, isSigned);
    const auto minutes = rationalAt(reader, entry.value + 8, isSigned);
    const auto seconds = rationalAt(reader, entry.value + 16, isSigned);
    if (!degrees || !minutes || !seconds || *degrees < 0 || *minutes < 0 || *seconds < 0)
        return std::nullopt;
    double decimal = *degrees + *minutes / 60.0 + *seconds / 3600.0;
    if (!std::isfinite(decimal) || decimal > maxAbs)
        return std::nullopt;
    if (direction == negativeRef && decimal != 0.0)
        decimal = -decimal;
    return decimal;
}

MeteringMode meteringModeFromCode(quint32 code) {
    switch (code) {
    case 1: return MeteringMode::Average;
    case 2: return MeteringMode::CenterWeighted;
    case 3: return MeteringMode::Spot;
    case 4: return MeteringMode::MultiSpot;
    case 5: return MeteringMode::Pattern;
    case 6: return MeteringMode::Partial;
    }
    return MeteringMode::Unknown;
}

WhiteBalance whiteBalanceFromCode(quint32 code) {
    switch (code) {
    case 0: return WhiteBalance::Auto;
    case 1: return WhiteBalance::Manual;
    }
    return WhiteBalance::Unknown;
}

// The TIFF structure in a JPEG: the APP1 segment that starts "Exif\0\0",
// found by walking marker headers with seeks rather than reading a fixed
// prefix or any pixel data.
QByteArray fromJpeg(QFile &file) {
    qint64 at = 2;
    const qint64 end = file.size();
    while (at + 2 <= end && file.seek(at)) {
        char byte = 0;
        if (file.read(&byte, 1) != 1 || uchar(byte) != 0xFF)
            break;
        // JPEG allows one or more 0xFF fill bytes before a marker code.
        uchar marker = 0xFF;
        while (marker == 0xFF && file.read(&byte, 1) == 1)
            marker = uchar(byte);
        if (marker == 0xFF || marker == 0xD9 || marker == 0xDA)  // EOF, the end, or the image data
            break;
        // Standalone markers (TEM, RST0..7, SOI) carry no length field.
        if (marker == 0x00 || marker == 0x01 || (marker >= 0xD0 && marker <= 0xD8)) {
            at = file.pos();
            continue;
        }
        const QByteArray lenBytes = file.read(2);
        if (lenBytes.size() < 2)
            break;
        const int length = uchar(lenBytes[0]) << 8 | uchar(lenBytes[1]);
        if (length < 2)
            break;
        const qint64 payloadStart = file.pos();
        if (marker == 0xE1 && length >= 8 && file.read(6) == QByteArray("Exif\0\0", 6))
            return file.read(length - 8);
        at = payloadStart + (length - 2);
    }
    return {};
}

// The one chunk of a PNG (eXIf, which holds the TIFF structure as it is) or
// a WebP (EXIF, in its RIFF container, sometimes with JPEG's prefix), found
// by walking the chunk headers with seeks rather than reading the pixels.
QByteArray chunk(QFile &file, bool webp) {
    qint64 at = webp ? 12 : 8;
    while (at + 8 <= file.size() && file.seek(at)) {
        const QByteArray header = file.read(8);
        if (header.size() < 8)
            break;
        const auto *p = reinterpret_cast<const uchar *>(header.constData());
        const quint32 length = webp ? quint32(p[4]) | quint32(p[5]) << 8 | quint32(p[6]) << 16 | quint32(p[7]) << 24
                                    : quint32(p[0]) << 24 | quint32(p[1]) << 16 | quint32(p[2]) << 8 | p[3];
        const QByteArray type = webp ? header.left(4) : header.mid(4, 4);
        if (type == (webp ? "EXIF" : "eXIf")) {
            QByteArray tiff = file.read(std::min<qint64>(length, 1024 * 1024));
            if (tiff.startsWith(QByteArray("Exif\0\0", 6)))
                tiff.remove(0, 6);
            return tiff;
        }
        if (!webp && type == "IEND")
            break;
        at += webp ? 8 + qint64(length) + (length & 1) : 12 + qint64(length);
    }
    return {};
}

}  // namespace

bool Tags::empty() const {
    return !taken.isValid() && make.isEmpty() && model.isEmpty() && lens.isEmpty() && exposure <= 0
           && aperture <= 0 && focalLength <= 0 && focal35 <= 0 && iso <= 0
           && !flashFired.has_value() && !exposureBias.has_value()
           && meteringMode == MeteringMode::Unknown && whiteBalance == WhiteBalance::Unknown
           && colorSpace == ColorSpace::Unknown && artist.isEmpty() && copyright.isEmpty()
           && software.isEmpty() && !hasGps();
}

QString Tags::camera() const {
    if (model.isEmpty())
        return make;
    if (make.isEmpty() || model.startsWith(make.section(' ', 0, 0), Qt::CaseInsensitive))
        return model;
    // "NIKON CORPORATION" says only "NIKON" in front of its model.
    return make.section(' ', 0, 0) + ' ' + model;
}

QString Tags::mapUrl() const {
    return hasGps() ? exif::mapUrl(*latitude, *longitude) : QString();
}

QString mapUrl(double latitude, double longitude) {
    if (!std::isfinite(latitude) || !std::isfinite(longitude)
        || latitude < -90.0 || latitude > 90.0 || longitude < -180.0 || longitude > 180.0)
        return {};
    const QString lat = QString::number(latitude == 0.0 ? 0.0 : latitude, 'f', 6);
    const QString lon = QString::number(longitude == 0.0 ? 0.0 : longitude, 'f', 6);
    return QStringLiteral("https://www.openstreetmap.org/?mlat=%1&mlon=%2#map=15/%1/%2").arg(lat, lon);
}

QString formatCoordinates(double latitude, double longitude) {
    if (!std::isfinite(latitude) || !std::isfinite(longitude)
        || latitude < -90.0 || latitude > 90.0 || longitude < -180.0 || longitude > 180.0)
        return {};
    const QChar latDir = latitude < 0 ? QChar('S') : QChar('N');
    const QChar lonDir = longitude < 0 ? QChar('W') : QChar('E');
    return QStringLiteral("%1° %2, %3° %4")
        .arg(QString::number(std::abs(latitude), 'f', 4))
        .arg(latDir)
        .arg(QString::number(std::abs(longitude), 'f', 4))
        .arg(lonDir);
}

QString formatAltitude(double meters) {
    if (!std::isfinite(meters))
        return {};
    const double rounded = std::round(meters * 10.0) / 10.0;
    if (std::abs(rounded) < 0.05)
        return QStringLiteral("0 m");
    const bool whole = std::abs(rounded - std::round(rounded)) < 0.05;
    return QStringLiteral("%1 m").arg(QString::number(whole ? std::round(rounded) : rounded, 'f', whole ? 0 : 1));
}

QString formatExposureBias(double ev) {
    if (!std::isfinite(ev))
        return {};
    const double rounded = std::round(ev * 10.0) / 10.0;
    if (std::abs(rounded) < 0.05)
        return QStringLiteral("0 EV");
    const bool whole = std::abs(rounded - std::round(rounded)) < 0.05;
    const QString sign = rounded > 0 ? QStringLiteral("+") : QStringLiteral("-");
    return QStringLiteral("%1%2 EV").arg(sign, QString::number(std::abs(rounded), 'f', whole ? 0 : 1));
}

QString meteringModeName(MeteringMode mode) {
    switch (mode) {
    case MeteringMode::Average: return QStringLiteral("Average");
    case MeteringMode::CenterWeighted: return QStringLiteral("Center-weighted");
    case MeteringMode::Spot: return QStringLiteral("Spot");
    case MeteringMode::MultiSpot: return QStringLiteral("Multi-spot");
    case MeteringMode::Pattern: return QStringLiteral("Pattern");
    case MeteringMode::Partial: return QStringLiteral("Partial");
    case MeteringMode::Unknown: break;
    }
    return {};
}

QString whiteBalanceName(WhiteBalance mode) {
    switch (mode) {
    case WhiteBalance::Auto: return QStringLiteral("Auto");
    case WhiteBalance::Manual: return QStringLiteral("Manual");
    case WhiteBalance::Unknown: break;
    }
    return {};
}

QString colorSpaceName(ColorSpace space) {
    switch (space) {
    case ColorSpace::SRgb: return QStringLiteral("sRGB");
    case ColorSpace::AdobeRgb: return QStringLiteral("Adobe RGB");
    case ColorSpace::Uncalibrated: return QStringLiteral("Uncalibrated");
    case ColorSpace::Unknown: break;
    }
    return {};
}

Tags parse(const QByteArray &tiff) {
    Tags tags;
    const Reader reader(tiff);
    if (!reader.valid())
        return tags;
    const QHash<quint16, Entry> image = entries(reader, reader.u32(4));
    tags.make = text(reader, image, 0x010F);
    tags.model = text(reader, image, 0x0110);
    tags.software = text(reader, image, 0x0131);
    tags.artist = text(reader, image, 0x013B);
    tags.copyright = text(reader, image, 0x8298);

    QHash<quint16, Entry> photo;
    if (const Entry exifIfd = image.value(0x8769); exifIfd.type == 4 || exifIfd.type == 13)
        photo = entries(reader, reader.u32(exifIfd.value));
    auto whole = [](double v) {
        return v > 0 && v <= std::numeric_limits<int>::max() ? int(v) : 0;
    };
    tags.exposure = number(reader, photo, 0x829A);
    tags.aperture = number(reader, photo, 0x829D);
    tags.iso = whole(number(reader, photo, 0x8827));
    tags.focalLength = number(reader, photo, 0x920A);
    tags.focal35 = whole(number(reader, photo, 0xA405));
    tags.lens = text(reader, photo, 0xA434);
    QString when = text(reader, photo, 0x9003);
    if (when.isEmpty())
        when = text(reader, image, 0x0132);
    tags.taken = QDateTime::fromString(when, "yyyy:MM:dd HH:mm:ss");

    if (const auto flash = uintValue(reader, photo, 0x9209))
        tags.flashFired = (*flash & 1u) != 0;
    if (photo.contains(0x9204)) {
        const Entry bias = photo.value(0x9204);
        if (bias.type == 10 || bias.type == 5) {
            if (auto ev = rationalAt(reader, bias.value, bias.type == 10)) {
                if (std::abs(*ev) <= 100.0)
                    tags.exposureBias = (*ev == 0.0) ? 0.0 : *ev;
            }
        }
    }
    if (const auto metering = uintValue(reader, photo, 0x9207))
        tags.meteringMode = meteringModeFromCode(*metering);
    if (const auto wb = uintValue(reader, photo, 0xA403))
        tags.whiteBalance = whiteBalanceFromCode(*wb);
    if (const auto cs = uintValue(reader, photo, 0xA001)) {
        if (*cs == 1) {
            tags.colorSpace = ColorSpace::SRgb;
        } else if (*cs == 0xFFFF) {
            tags.colorSpace = ColorSpace::Uncalibrated;
            if (const Entry interopIfd = photo.value(0xA005); interopIfd.type == 4 || interopIfd.type == 13) {
                const QHash<quint16, Entry> interop = entries(reader, reader.u32(interopIfd.value));
                if (text(reader, interop, 0x0001).compare(QLatin1String("R03"), Qt::CaseInsensitive) == 0)
                    tags.colorSpace = ColorSpace::AdobeRgb;
            }
        }
    }

    if (const Entry gpsIfd = image.value(0x8825); gpsIfd.type == 4 || gpsIfd.type == 13) {
        const QHash<quint16, Entry> gps = entries(reader, reader.u32(gpsIfd.value));
        const auto lat = gpsCoordinate(reader, gps, 0x0001, 0x0002, 'N', 'S', 90.0);
        const auto lon = gpsCoordinate(reader, gps, 0x0003, 0x0004, 'E', 'W', 180.0);
        if (lat && lon) {
            tags.latitude = lat;
            tags.longitude = lon;
            if (gps.contains(0x0006)) {
                const Entry altEntry = gps.value(0x0006);
                if (altEntry.type == 5 || altEntry.type == 10) {
                    if (auto alt = rationalAt(reader, altEntry.value, altEntry.type == 10)) {
                        const auto altRef = uintValue(reader, gps, 0x0005);
                        if (!altRef || *altRef == 0 || *altRef == 1) {
                            double meters = *alt;
                            if (altRef && *altRef == 1 && meters != 0.0)
                                meters = -std::abs(meters);
                            if (meters == 0.0)
                                meters = 0.0;
                            if (std::isfinite(meters))
                                tags.altitude = meters;
                        }
                    }
                }
            }
        }
    }
    return tags;
}

Tags read(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    // Only what holds the tags is read: a JPEG's start, a PNG's or WebP's one
    // chunk, a TIFF's first megabyte. Read, not mapped: a file another program
    // cuts short as it saves would crash a mapping with SIGBUS.
    const QByteArray head = file.peek(16);
    if (head.startsWith("\xFF\xD8"))
        return parse(fromJpeg(file));
    if (head.startsWith("\x89PNG\r\n\x1a\n"))
        return parse(chunk(file, false));
    if (head.startsWith("RIFF") && head.mid(8, 4) == "WEBP")
        return parse(chunk(file, true));
    if (head.startsWith("II*") || head.startsWith(QByteArray("MM\0*", 4)))
        return parse(file.read(1024 * 1024));
    return {};
}

}  // namespace exif
