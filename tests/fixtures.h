#pragma once

// Pictures the tests make for themselves: a camera's EXIF written into a
// JPEG, and a made-up fjord to look at in the README's screenshots.

#include <QBuffer>
#include <QByteArray>
#include <QFile>
#include <QImage>
#include <QLinearGradient>
#include <QList>
#include <QPainter>
#include <QPainterPath>
#include <QProcess>
#include <QRadialGradient>
#include <QtEndian>

namespace fixtures {

// A camera's EXIF, as the TIFF structure inside a JPEG's APP1 segment.
struct Tag {
    quint16 tag;
    quint16 type;
    quint32 count;
    QByteArray value;
};
inline Tag ascii(quint16 tag, const QByteArray &text) { return {tag, 2, quint32(text.size() + 1), text + '\0'}; }
inline Tag shortTag(quint16 tag, quint16 value) {
    QByteArray bytes(2, 0);
    qToLittleEndian(value, bytes.data());
    return {tag, 3, 1, bytes};
}
inline Tag longTag(quint16 tag, quint32 value) {
    QByteArray bytes(4, 0);
    qToLittleEndian(value, bytes.data());
    return {tag, 4, 1, bytes};
}
inline Tag rational(quint16 tag, quint32 numerator, quint32 denominator) {
    QByteArray bytes(8, 0);
    qToLittleEndian(numerator, bytes.data());
    qToLittleEndian(denominator, bytes.data() + 4);
    return {tag, 5, 1, bytes};
}

inline QByteArray tiff(QList<Tag> image, const QList<Tag> &photo) {
    const quint32 imageAt = 8, photoAt = imageAt + 2 + quint32(image.size() + 1) * 12 + 4;
    const quint32 dataAt = photoAt + 2 + quint32(photo.size()) * 12 + 4;
    image.append(longTag(0x8769, photoAt));
    QByteArray out("II*\0", 4), data;
    auto u16 = [&](quint16 v) { QByteArray b(2, 0); qToLittleEndian(v, b.data()); out += b; };
    auto u32 = [&](quint32 v) { QByteArray b(4, 0); qToLittleEndian(v, b.data()); out += b; };
    u32(imageAt);
    for (const QList<Tag> &ifd : {image, photo}) {
        u16(quint16(ifd.size()));
        for (const Tag &tag : ifd) {
            u16(tag.tag);
            u16(tag.type);
            u32(tag.count);
            if (tag.value.size() <= 4) {
                out += tag.value + QByteArray(4 - tag.value.size(), 0);
            } else {
                u32(dataAt + quint32(data.size()));
                data += tag.value;
            }
        }
        u32(0);
    }
    return out + data;
}

// A JPEG of the image with the camera's tags in it.
inline QByteArray jpegWithExif(const QImage &image, const QList<Tag> &camera, const QList<Tag> &photo, int quality = 90) {
    QByteArray jpeg;
    QBuffer buffer(&jpeg);
    buffer.open(QIODevice::WriteOnly);
    if (!image.save(&buffer, "JPEG", quality))
        return {};
    const QByteArray exif = QByteArray("Exif\0\0", 6) + tiff(camera, photo);
    QByteArray segment("\xFF\xE1");
    segment += char((exif.size() + 2) >> 8);
    segment += char((exif.size() + 2) & 0xFF);
    jpeg.insert(2, segment + exif);
    return jpeg;
}

// Synthesizes a minimal iPhone-style tiled HEIC photo using ffmpeg's libx265:
// item 1 is a 32x24 gray thumbnail (placed before the primary image), items
// 2..5 are 64x64 HEVC tiles (red, green, blue, yellow), item 6 (pitm) is a
// 2x2 grid cropped to 120x100 and rotated 90 degrees CCW (100x120 upright),
// and optional item 7 carries EXIF TIFF data.
inline bool heicGrid(const QString &directory, const QString &outputPath, const QByteArray &exifTiff = {}) {
    auto be16 = [](quint16 v) {
        QByteArray b(2, 0);
        qToBigEndian(v, b.data());
        return b;
    };
    auto be32 = [](quint32 v) {
        QByteArray b(4, 0);
        qToBigEndian(v, b.data());
        return b;
    };
    auto box = [&](const char type[4], const QByteArray &data) {
        return be32(quint32(8 + data.size())) + QByteArray(type, 4) + data;
    };
    auto fullbox = [&](const char type[4], quint8 version, quint32 flags, const QByteArray &data) {
        return box(type, be32((quint32(version) << 24) | (flags & 0xFFFFFF)) + data);
    };
    auto findBox = [](const QByteArray &buf, const char target[4], qsizetype start, qsizetype end,
                      QByteArray *body, QByteArray *whole) -> bool {
        qsizetype pos = start;
        while (pos + 8 <= end) {
            const quint32 sz = qFromBigEndian<quint32>(reinterpret_cast<const uchar *>(buf.constData() + pos));
            if (sz < 8 || pos + qsizetype(sz) > end)
                break;
            if (buf.mid(pos + 4, 4) == QByteArray(target, 4)) {
                if (body)
                    *body = buf.mid(pos + 8, qsizetype(sz) - 8);
                if (whole)
                    *whole = buf.mid(pos, qsizetype(sz));
                return true;
            }
            pos += qsizetype(sz);
        }
        return false;
    };

    struct Encoded {
        QByteArray hvcc;
        QByteArray sample;
    };
    auto encode = [&](const QString &color, int w, int h, const QString &name) -> Encoded {
        const QString mp4 = directory + "/" + name + ".mp4";
        QProcess proc;
        proc.start("ffmpeg", {"-v", "error", "-y", "-f", "lavfi", "-i",
                              QString("color=c=%1:s=%2x%3:d=0.04").arg(color).arg(w).arg(h),
                              "-frames:v", "1", "-c:v", "libx265", "-pix_fmt", "yuv420p",
                              "-x265-params", "log-level=error", mp4});
        if (!proc.waitForFinished(60000) || proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0)
            return {};
        QFile f(mp4);
        if (!f.open(QIODevice::ReadOnly))
            return {};
        const QByteArray raw = f.readAll();
        QByteArray moov, trak, mdia, minf, stbl, stsd, stsz, stco, hvcc;
        if (!findBox(raw, "moov", 0, raw.size(), &moov, nullptr)
            || !findBox(moov, "trak", 0, moov.size(), &trak, nullptr)
            || !findBox(trak, "mdia", 0, trak.size(), &mdia, nullptr)
            || !findBox(mdia, "minf", 0, mdia.size(), &minf, nullptr)
            || !findBox(minf, "stbl", 0, minf.size(), &stbl, nullptr)
            || !findBox(stbl, "stsd", 0, stbl.size(), &stsd, nullptr)
            || !findBox(stbl, "stsz", 0, stbl.size(), &stsz, nullptr)
            || !findBox(stbl, "stco", 0, stbl.size(), &stco, nullptr)
            || stsd.size() < 94 || stsz.size() < 12 || stco.size() < 12)
            return {};
        const quint32 entrySize = qFromBigEndian<quint32>(reinterpret_cast<const uchar *>(stsd.constData() + 8));
        if (8 + qsizetype(entrySize) > stsd.size()
            || !findBox(stsd, "hvcC", 8 + 86, 8 + qsizetype(entrySize), nullptr, &hvcc))
            return {};
        quint32 sampleSize = qFromBigEndian<quint32>(reinterpret_cast<const uchar *>(stsz.constData() + 4));
        if (sampleSize == 0) {
            if (stsz.size() < 16)
                return {};
            sampleSize = qFromBigEndian<quint32>(reinterpret_cast<const uchar *>(stsz.constData() + 12));
        }
        const quint32 sampleOffset = qFromBigEndian<quint32>(reinterpret_cast<const uchar *>(stco.constData() + 8));
        if (qsizetype(sampleOffset) + qsizetype(sampleSize) > raw.size())
            return {};
        return {hvcc, raw.mid(qsizetype(sampleOffset), qsizetype(sampleSize))};
    };

    const Encoded thumb = encode("gray", 32, 24, "heic_thumb");
    const Encoded t0 = encode("red", 64, 64, "heic_t0");
    const Encoded t1 = encode("green", 64, 64, "heic_t1");
    const Encoded t2 = encode("blue", 64, 64, "heic_t2");
    const Encoded t3 = encode("yellow", 64, 64, "heic_t3");
    if (thumb.sample.isEmpty() || t0.sample.isEmpty() || t1.sample.isEmpty() || t2.sample.isEmpty() || t3.sample.isEmpty())
        return false;

    const bool hasExif = !exifTiff.isEmpty();
    const QByteArray exifPayload = hasExif ? (be32(6) + QByteArray("Exif\0\0", 6) + exifTiff) : QByteArray();

    const QByteArray ftyp = box("ftyp", QByteArray("heic", 4) + be32(0) + "mif1" + "heic");
    const QByteArray hdlr = fullbox("hdlr", 0, 0, be32(0) + "pict" + QByteArray(13, '\0'));
    const QByteArray pitm = fullbox("pitm", 0, 0, be16(6));

    QByteArray infe;
    for (quint16 id = 1; id <= 5; ++id)
        infe += fullbox("infe", 2, 1, be16(id) + be16(0) + QByteArray("hvc1\0", 5));
    infe += fullbox("infe", 2, 0, be16(6) + be16(0) + QByteArray("grid\0", 5));
    if (hasExif)
        infe += fullbox("infe", 2, 0, be16(7) + be16(0) + QByteArray("Exif\0", 5));
    const QByteArray iinf = fullbox("iinf", 0, 0, be16(hasExif ? 7 : 6) + infe);

    QByteArray irefBody = box("thmb", be16(1) + be16(1) + be16(6))
                          + box("dimg", be16(6) + be16(4) + be16(2) + be16(3) + be16(4) + be16(5));
    if (hasExif)
        irefBody += box("cdsc", be16(7) + be16(1) + be16(6));
    const QByteArray iref = fullbox("iref", 0, 0, irefBody);

    // Properties (1-indexed): 1=thumb hvcC, 2=32x24, 3..6=tile hvcC, 7=64x64, 8=120x100, 9=irot 90 CCW.
    const QByteArray ipco = box("ipco",
        thumb.hvcc
        + fullbox("ispe", 0, 0, be32(32) + be32(24))
        + t0.hvcc + t1.hvcc + t2.hvcc + t3.hvcc
        + fullbox("ispe", 0, 0, be32(64) + be32(64))
        + fullbox("ispe", 0, 0, be32(120) + be32(100))
        + box("irot", QByteArray(1, char(1))));

    auto ipmaEntry = [&](quint16 id, const QList<std::pair<quint8, bool>> &props) {
        QByteArray out = be16(id) + char(props.size());
        for (const auto &[idx, essential] : props)
            out += char((essential ? 0x80 : 0) | idx);
        return out;
    };
    const QByteArray ipma = fullbox("ipma", 0, 0,
        be32(6)
        + ipmaEntry(1, {{1, true}, {2, false}})
        + ipmaEntry(2, {{3, true}, {7, false}})
        + ipmaEntry(3, {{4, true}, {7, false}})
        + ipmaEntry(4, {{5, true}, {7, false}})
        + ipmaEntry(5, {{6, true}, {7, false}})
        + ipmaEntry(6, {{8, false}, {9, true}}));
    const QByteArray iprp = box("iprp", ipco + ipma);

    // 2x2 tile grid, 120x100 output dimensions (cropped from 128x128).
    const QByteArray gridDesc = QByteArray("\x00\x00\x01\x01", 4) + be16(120) + be16(100);
    const QByteArray idat = box("idat", gridDesc);

    struct Item {
        quint16 id;
        quint16 cm;
        QByteArray data;
    };
    QList<Item> items{{1, 0, thumb.sample}, {2, 0, t0.sample}, {3, 0, t1.sample},
                      {4, 0, t2.sample},    {5, 0, t3.sample}, {6, 1, gridDesc}};
    if (hasExif)
        items << Item{7, 0, exifPayload};

    auto build = [&](quint32 mdatOffset) -> std::pair<QByteArray, quint32> {
        QByteArray ilocBody = QByteArray("\x44\x00", 2) + be16(quint16(items.size()));
        quint32 cur = mdatOffset;
        QByteArray mdatChunks;
        for (const Item &item : items) {
            quint32 off = 0;
            if (item.cm == 0) {
                off = cur;
                cur += quint32(item.data.size());
                mdatChunks += item.data;
            }
            ilocBody += be16(item.id) + be16(item.cm) + be16(0) + be16(1)
                        + be32(off) + be32(quint32(item.data.size()));
        }
        const QByteArray iloc = fullbox("iloc", 1, 0, ilocBody);
        const QByteArray meta = fullbox("meta", 0, 0, hdlr + pitm + iinf + iref + iprp + iloc + idat);
        const QByteArray mdat = box("mdat", mdatChunks);
        return {ftyp + meta + mdat, quint32(ftyp.size() + meta.size() + 8)};
    };

    const quint32 mdatOff = build(0).second;
    const QByteArray bytes = build(mdatOff).first;
    QFile out(outputPath);
    return out.open(QIODevice::WriteOnly) && out.write(bytes) == bytes.size();
}

// A fjord in flat colours: a sky, a sun low between two ranges of peaks,
// still water with its light on it, and a dark shore with two spruces.
// `light` runs from night (0) through dusk to day (1); `shift` moves the
// peaks along, so a set of them reads as different shots of one place.
struct Palette {
    QColor skyTop, skyLow, glow, far, near, water, shore;
};

inline Palette palette(int kind) {
    switch (kind % 6) {
    case 0: return {"#0e1422", "#5a4a3c", "#e8a860", "#2f3748", "#1d2232", "#3c3a3c", "#06090f"};  // dusk
    case 1: return {"#3d6fa8", "#cfe0ee", "#fff6d8", "#7a93ad", "#4f6884", "#6f93b4", "#1e2a36"};  // noon
    case 2: return {"#2a2140", "#e59a7a", "#ffd6a0", "#5b5070", "#3a3352", "#7a6377", "#130f1f"};  // dawn
    case 3: return {"#05070d", "#141b2e", "#c8d4f0", "#1a2133", "#10141f", "#161c2a", "#020305"};  // night
    case 4: return {"#8a97a3", "#d6dbdf", "#f4f2ea", "#a6b0b9", "#8c98a4", "#b4bdc5", "#3c444c"};  // fog
    default: return {"#1f3b54", "#9fc3d6", "#ffffff", "#e8eef3", "#b9c9d6", "#6e8fa8", "#2c3a46"};  // snow
    }
}

inline QImage fjord(QSize size, int kind, double shift = 0) {
    const Palette p = palette(kind);
    QImage image(size, QImage::Format_RGB32);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    const double w = size.width(), h = size.height(), horizon = h * 0.62;
    auto x = [&](double f) { return w * f; };
    auto y = [&](double f) { return h * f; };

    QLinearGradient sky(0, 0, 0, horizon);
    sky.setColorAt(0, p.skyTop);
    sky.setColorAt(1, p.skyLow);
    painter.fillRect(QRectF(0, 0, w, horizon), sky);
    const QPointF sun(x(0.46 + shift * 0.1), horizon - y(0.02));
    QRadialGradient glow(sun, h * 0.35);
    QColor bright = p.glow;
    bright.setAlpha(150);
    glow.setColorAt(0, bright);
    glow.setColorAt(1, Qt::transparent);
    painter.fillRect(QRectF(0, 0, w, horizon), glow);
    painter.setPen(Qt::NoPen);
    painter.setBrush(p.glow);
    painter.drawEllipse(sun, h * 0.045, h * 0.045);

    auto range = [&](const QList<QPointF> &peaks, const QColor &colour) {
        QPainterPath path(QPointF(0, horizon));
        for (const QPointF &peak : peaks)
            path.lineTo(x(peak.x() + shift * 0.05), y(peak.y()));
        path.lineTo(w, horizon);
        path.closeSubpath();
        painter.setBrush(colour);
        painter.drawPath(path);
    };
    range({{0, 0.38}, {0.09, 0.31}, {0.17, 0.39}, {0.25, 0.27}, {0.36, 0.40}, {0.6, 0.43}, {0.78, 0.38},
           {0.88, 0.46}, {1, 0.35}},
          p.far);
    range({{0, 0.48}, {0.11, 0.41}, {0.21, 0.50}, {0.3, 0.45}, {0.41, 0.56}, {0.62, 0.58}, {0.7, 0.53},
           {0.79, 0.50}, {0.87, 0.55}, {0.95, 0.48}, {1, 0.50}},
          p.near);

    QLinearGradient water(0, horizon, 0, h);
    QColor lit = p.water.lighter(115);
    water.setColorAt(0, lit);
    water.setColorAt(1, p.water.darker(160));
    painter.fillRect(QRectF(0, horizon, w, h - horizon), water);
    QColor shine = p.glow;
    shine.setAlpha(70);
    painter.setBrush(shine);
    for (int i = 0; i < 4; ++i) {
        const double band = horizon + y(0.03 + i * 0.045), half = w * (0.07 - i * 0.014);
        painter.drawRect(QRectF(sun.x() - half, band, half * 2, y(0.012)));
    }

    QPainterPath shore(QPointF(0, y(0.82)));
    shore.cubicTo(x(0.12), y(0.76), x(0.24), y(0.79), x(0.33), y(0.86));
    shore.cubicTo(x(0.4), y(0.92), x(0.44), y(1.0), x(0.45), h);
    shore.lineTo(0, h);
    shore.closeSubpath();
    QPainterPath right(QPointF(w, y(0.85)));
    right.cubicTo(x(0.9), y(0.87), x(0.83), y(0.92), x(0.79), h);
    right.lineTo(w, h);
    right.closeSubpath();
    painter.setBrush(p.shore);
    painter.drawPath(shore);
    painter.drawPath(right);
    for (const auto &[at, tall] : QList<std::pair<double, double>>{{0.085, 0.13}, {0.115, 0.09}}) {
        QPolygonF tree({QPointF(x(at), y(0.79) - y(tall)), QPointF(x(at) - y(0.012), y(0.80)),
                        QPointF(x(at) + y(0.012), y(0.80))});
        painter.drawPolygon(tree);
    }
    return image;
}

}  // namespace fixtures
