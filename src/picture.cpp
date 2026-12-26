#include "picture.h"

#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPixelFormat>
#include <QProcess>
#include <QSemaphore>
#include <QSet>
#include <QTransform>
#include <QtEndian>
#include <algorithm>
#include <cmath>
#include <memory>
#include <unistd.h>

#include "probe.h"

namespace picture {

namespace {

QString formatName(const QByteArray &format) {
    static const QHash<QByteArray, QString> names{
        {"jpeg", "JPEG"}, {"jpg", "JPEG"}, {"png", "PNG"}, {"webp", "WebP"}, {"gif", "GIF"}, {"bmp", "BMP"},
        {"tiff", "TIFF"}, {"tif", "TIFF"}, {"svg", "SVG"}, {"svgz", "SVG"}, {"heic", "HEIF"}, {"heif", "HEIF"},
        {"hif", "HEIF"},  {"avif", "AVIF"}, {"jxl", "JPEG XL"}, {"ico", "ICO"}, {"icns", "ICNS"}, {"tga", "TGA"},
    };
    return names.value(format.toLower(), QString::fromLatin1(format).toUpper());
}

// Inspects the file's magic bytes to recognize still-image containers that
// ffmpeg can decode when Qt lacks an image plugin (HEIF/HEIC, AVIF, JPEG XL),
// without misclassifying regular MP4/MOV videos or arbitrary broken files.
QString detectExternalStillFormat(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    QByteArray head = file.read(64);
    if (head.size() < 2)
        return {};
    // Naked JPEG XL codestream or ISOBMFF JPEG XL container.
    if (uchar(head[0]) == 0xFF && uchar(head[1]) == 0x0A)
        return QStringLiteral("JPEG XL");
    if (head.startsWith(QByteArray("\x00\x00\x00\x0CJXL \x0D\x0A\x87\x0A", 12)))
        return QStringLiteral("JPEG XL");
    // ISOBMFF ftyp box: size (4), "ftyp" (4), major_brand (4), minor_version (4), compatible_brands[] (4 each).
    if (head.size() < 16 || head.mid(4, 4) != "ftyp")
        return {};
    const quint32 boxSize = qFromBigEndian<quint32>(reinterpret_cast<const uchar *>(head.constData()));
    if (boxSize < 16)
        return {};
    const qint64 want = std::min<qint64>(boxSize, 512);
    if (head.size() < want)
        head += file.read(want - head.size());

    const QByteArray major = head.mid(8, 4);
    QList<QByteArray> brands;
    for (qsizetype at = 16; at + 4 <= std::min<qsizetype>(head.size(), qsizetype(want)); at += 4)
        brands << head.mid(at, 4);

    static const QSet<QByteArray> heifBrands{"heic", "heix", "hevc", "hevx", "heim", "heis", "hevm", "hevs"};
    static const QSet<QByteArray> avifBrands{"avif", "avis"};
    static const QSet<QByteArray> metaBrands{"mif1", "msf1", "miaf"};

    if (major == "jxl ")
        return QStringLiteral("JPEG XL");
    if (avifBrands.contains(major))
        return QStringLiteral("AVIF");
    if (heifBrands.contains(major))
        return QStringLiteral("HEIF");
    if (metaBrands.contains(major)) {
        for (const QByteArray &brand : brands) {
            if (avifBrands.contains(brand))
                return QStringLiteral("AVIF");
            if (brand == "jxl ")
                return QStringLiteral("JPEG XL");
        }
        return QStringLiteral("HEIF");
    }
    return {};
}

QByteArray runTool(const QString &name, const QStringList &arguments, int timeoutMs,
                   const std::atomic_bool *cancelled, QString *error, bool lowPriority = false) {
    if (cancelled && *cancelled)
        return {};
    const QString tool = probe::toolPath(name);
    if (tool.isEmpty()) {
        if (error)
            *error = name + QStringLiteral(" was not found.");
        return {};
    }
    QProcess process;
    if (lowPriority)
        process.setChildProcessModifier([] { (void)::nice(10); });
    process.start(tool, arguments);
    if (!process.waitForStarted(5000)) {
        if (error)
            *error = name + QStringLiteral(" could not be started.");
        return {};
    }
    QElapsedTimer clock;
    clock.start();
    while (!process.waitForFinished(100) && process.state() != QProcess::NotRunning) {
        if (cancelled && *cancelled) {
            process.kill();
            process.waitForFinished(1000);
            return {};
        }
        if (clock.elapsed() > timeoutMs) {
            process.kill();
            process.waitForFinished(1000);
            if (error)
                *error = name + QStringLiteral(" took too long.");
            return {};
        }
    }
    if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        if (error) {
            const QString message = QString::fromUtf8(process.readAllStandardError()).trimmed().section('\n', -1);
            *error = message.isEmpty() ? name + QStringLiteral(" could not read this file.") : message;
        }
        return {};
    }
    return process.readAllStandardOutput();
}

// Cap concurrent low-priority ffmpeg thumbnail decodes so a grid of large HEIC
// photos doesn't saturate CPU or memory on high-core machines.
struct ThumbnailSlot {
    QSemaphore &semaphore;
    bool held = false;

    static QSemaphore &pool() {
        static QSemaphore permits(2);
        return permits;
    }

    explicit ThumbnailSlot(const std::atomic_bool *cancelled) : semaphore(pool()) {
        while (!held) {
            if (cancelled && *cancelled)
                return;
            if (semaphore.tryAcquire(1, 50))
                held = true;
        }
    }
    ~ThumbnailSlot() {
        if (held)
            semaphore.release();
    }
};

int displayRotation(const QJsonObject &object) {
    for (const QJsonValue &value : object.value("side_data_list").toArray()) {
        const QJsonObject side = value.toObject();
        if (side.value("rotation").isDouble())
            return side.value("rotation").toInt();
    }
    return 0;
}

bool hasAlphaPixFmt(const QString &pixFmt) {
    for (const QLatin1String prefix : {QLatin1String("rgba"), QLatin1String("bgra"), QLatin1String("argb"),
                                       QLatin1String("abgr"), QLatin1String("yuva"), QLatin1String("gbrap"),
                                       QLatin1String("ya8"), QLatin1String("ya16"), QLatin1String("ayuv"),
                                       QLatin1String("vuya"), QLatin1String("pal8")}) {
        if (pixFmt.startsWith(prefix))
            return true;
    }
    return false;
}

bool readWithFfprobe(const QString &path, const QString &detectedFormat, const std::atomic_bool *cancelled,
                     Info *info, bool lowPriority = false) {
    if (probe::toolPath("ffmpeg").isEmpty())
        return false;
    const QString absolute = QFileInfo(path).absoluteFilePath();
    const QByteArray output = runTool(
        "ffprobe",
        {"-v", "error", "-print_format", "json", "-show_streams", "-show_stream_groups", "--", absolute},
        15000, cancelled, nullptr, lowPriority);
    if (output.isEmpty())
        return false;

    QJsonParseError parseError;
    const QJsonObject root = QJsonDocument::fromJson(output, &parseError).object();
    if (parseError.error != QJsonParseError::NoError || root.isEmpty())
        return false;

    const QJsonArray streams = root.value("streams").toArray();
    const QJsonArray groups = root.value("stream_groups").toArray();

    QHash<int, QJsonObject> streamByIndex;
    for (const QJsonValue &value : streams) {
        const QJsonObject stream = value.toObject();
        streamByIndex.insert(stream.value("index").toInt(-1), stream);
    }

    struct Candidate {
        QSize size;
        int rotation = 0;
        QString codec;
        QString pixFmt;
        qint64 area() const { return qint64(size.width()) * size.height(); }
        bool valid() const { return size.width() > 0 && size.height() > 0; }
    };

    auto fromGrid = [&](const QJsonObject &group) -> Candidate {
        Candidate candidate;
        const QJsonArray components = group.value("components").toArray();
        if (components.isEmpty())
            return candidate;
        const QJsonObject comp = components.first().toObject();
        int width = comp.value("width").toInt();
        int height = comp.value("height").toInt();
        if (width <= 0)
            width = comp.value("coded_width").toInt();
        if (height <= 0)
            height = comp.value("coded_height").toInt();
        candidate.size = QSize(width, height);
        candidate.rotation = displayRotation(group);
        const QJsonArray sub = comp.value("subcomponents").toArray();
        if (!sub.isEmpty()) {
            const QJsonObject tile = streamByIndex.value(sub.first().toObject().value("stream_index").toInt(-1));
            candidate.codec = tile.value("codec_name").toString();
            candidate.pixFmt = tile.value("pix_fmt").toString();
            if (candidate.rotation == 0)
                candidate.rotation = displayRotation(tile);
        }
        return candidate;
    };

    auto fromStream = [](const QJsonObject &stream) -> Candidate {
        Candidate candidate;
        candidate.size = QSize(stream.value("width").toInt(), stream.value("height").toInt());
        candidate.rotation = displayRotation(stream);
        candidate.codec = stream.value("codec_name").toString();
        candidate.pixFmt = stream.value("pix_fmt").toString();
        return candidate;
    };

    Candidate defaultGrid, largestGrid;
    for (const QJsonValue &value : groups) {
        const QJsonObject group = value.toObject();
        const QString type = group.value("type").toString();
        if (type != QLatin1String("Tile Grid"))
            continue;
        const Candidate candidate = fromGrid(group);
        if (!candidate.valid())
            continue;
        const bool isDefault = group.value("disposition").toObject().value("default").toInt() != 0;
        if (isDefault && !defaultGrid.valid())
            defaultGrid = candidate;
        if (candidate.area() > largestGrid.area())
            largestGrid = candidate;
    }

    Candidate defaultStream, largestIndependent, largestAny;
    for (const QJsonValue &value : streams) {
        const QJsonObject stream = value.toObject();
        if (stream.value("codec_type").toString() != QLatin1String("video"))
            continue;
        const Candidate candidate = fromStream(stream);
        if (!candidate.valid())
            continue;
        const QJsonObject disp = stream.value("disposition").toObject();
        const bool isDefault = disp.value("default").toInt() != 0;
        const bool attached = disp.value("attached_pic").toInt() != 0;
        const bool dependent = disp.value("dependent").toInt() != 0;
        if (isDefault && !attached && !dependent && !defaultStream.valid())
            defaultStream = candidate;
        if (!attached && !dependent && candidate.area() > largestIndependent.area())
            largestIndependent = candidate;
        if (candidate.area() > largestAny.area())
            largestAny = candidate;
    }

    const Candidate chosen = defaultGrid.valid()        ? defaultGrid
                             : defaultStream.valid()    ? defaultStream
                             : largestGrid.valid()      ? largestGrid
                             : largestIndependent.valid() ? largestIndependent
                                                        : largestAny;
    if (!chosen.valid())
        return false;

    QSize size = chosen.size;
    if (std::abs(chosen.rotation) % 180 == 90)
        size.transpose();

    QString format = detectedFormat;
    if (chosen.codec == QLatin1String("av1"))
        format = QStringLiteral("AVIF");
    else if (chosen.codec == QLatin1String("jpegxl"))
        format = QStringLiteral("JPEG XL");

    info->format = format;
    info->size = size;
    info->frames = 1;
    info->animated = false;
    info->vector = false;
    info->transparent = hasAlphaPixFmt(chosen.pixFmt);
    info->external = true;
    info->exif = exif::read(path);
    return true;
}

QSize coverScaledSize(const QSize &source, const QSize &coverSize) {
    if (source.isEmpty() || coverSize.isEmpty())
        return {};
    const double scale = std::max(double(coverSize.width()) / source.width(),
                                  double(coverSize.height()) / source.height());
    if (scale >= 1.0)
        return {};
    return QSize(std::max(1, qRound(source.width() * scale)),
                 std::max(1, qRound(source.height() * scale)));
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

Info read(const QString &path, const std::atomic_bool *cancelled) {
    Info info;
    if (cancelled && *cancelled)
        return info;
    const QFileInfo file(path);
    info.bytes = file.size();
    QImageReader reader(path);
    reader.setAutoTransform(true);
    if (!reader.canRead()) {
        const QString external = detectExternalStillFormat(path);
        if (!external.isEmpty()) {
            if (readWithFfprobe(path, external, cancelled, &info))
                return info;
            if (cancelled && *cancelled)
                return info;
            if (probe::toolPath("ffmpeg").isEmpty() || probe::toolPath("ffprobe").isEmpty()) {
                info.error = QStringLiteral("Install ffmpeg or kimageformats to read ") + external
                             + QStringLiteral(" pictures: ") + file.fileName();
                return info;
            }
        }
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

QImage load(const QString &path, int rotation, QString *error, const std::atomic_bool *cancelled,
            const QSize &coverSize, bool lowPriority) {
    if (cancelled && *cancelled)
        return {};
    QImage image;
    QImageReader reader(path);
    reader.setAutoTransform(true);
    if (reader.canRead()) {
        const QSize size = reader.size();
        const bool turned = reader.transformation() & QImageIOHandler::TransformationRotate90;
        const QSize upright = turned ? size.transposed() : size;
        if (const QSize target = coverScaledSize(upright, coverSize); target.isValid())
            reader.setScaledSize(turned ? target.transposed() : target);
        image = reader.read();
        if (image.isNull()) {
            if (error)
                *error = reader.errorString();
            return image;
        }
    } else {
        const QString external = detectExternalStillFormat(path);
        if (external.isEmpty()) {
            if (error)
                *error = reader.errorString();
            return {};
        }
        std::unique_ptr<ThumbnailSlot> slot;
        if (lowPriority) {
            slot = std::make_unique<ThumbnailSlot>(cancelled);
            if (!slot->held)
                return {};
        }
        QSize scaledTarget;
        if (!coverSize.isEmpty()) {
            Info probed;
            if (readWithFfprobe(path, external, cancelled, &probed, lowPriority))
                scaledTarget = coverScaledSize(probed.size, coverSize);
            if (cancelled && *cancelled)
                return {};
        }
        const QString absolute = QFileInfo(path).absoluteFilePath();
        // No -vf here: HEIF tile grids already use an internal complex
        // filtergraph in ffmpeg, which rejects an additional simple -vf.
        // Output -s WxH works after grid stitching and rotation, and piping
        // uncompressed BMP avoids multi-second PNG encoding on 12+ MP photos.
        QStringList args{"-nostdin", "-v", "error", "-i", absolute, "-an", "-sn", "-dn", "-frames:v", "1"};
        if (scaledTarget.isValid())
            args << QStringLiteral("-s") << QStringLiteral("%1x%2").arg(scaledTarget.width()).arg(scaledTarget.height());
        args << QStringLiteral("-f") << QStringLiteral("image2pipe") << QStringLiteral("-c:v")
             << QStringLiteral("bmp") << QStringLiteral("-");
        const QByteArray bmp = runTool("ffmpeg", args, 30000, cancelled, error, lowPriority);
        if (bmp.isEmpty())
            return {};
        image = QImage::fromData(bmp, "BMP");
        if (image.isNull()) {
            if (error)
                *error = QStringLiteral("ffmpeg gave a picture that could not be read.");
            return {};
        }
    }
    if (cancelled && *cancelled)
        return {};
    if (const QSize target = coverScaledSize(image.size(), coverSize); target.isValid())
        image = image.scaled(target, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    if (rotation % 360 != 0)
        image = image.transformed(QTransform().rotate(rotation));
    return image;
}

}  // namespace picture
