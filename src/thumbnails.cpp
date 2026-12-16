#include "thumbnails.h"

#include <QCache>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QMutex>
#include <QProcess>
#include <QRunnable>
#include <QSaveFile>
#include <QSemaphore>
#include <QStandardPaths>
#include <QThread>
#include <QUrl>
#include <QtConcurrent>
#include <atomic>
#include <utime.h>

#include "frames.h"
#include "playlist.h"
#include "positions.h"
#include "probe.h"

namespace {

// One size on disk so resizing the window does not re-decode the library.
constexpr int thumbWidth = 480;

QThreadPool &filmstrips() {
    static QThreadPool *pool = [] {
        auto *created = new QThreadPool;
        created->setMaxThreadCount(2);
        return created;
    }();
    return *pool;
}

QCache<QString, QImage> &memoryThumbs() {
    static QCache<QString, QImage> cache(96 * 1024); // costs are KiB
    return cache;
}

QMutex &memoryLock() {
    static QMutex mutex;
    return mutex;
}

// kimageformats' HEIF plugin ignores scaled decode and materialises the whole
// picture (~280 MB), then blows libheif's 256 MB process limit when several
// tiles decode at once — and has double-freed under that load. ffmpeg scales
// in one pass.
bool heifLike(const QString &path) {
    const QString suffix = QFileInfo(path).suffix().toLower();
    return suffix == QLatin1String("heic") || suffix == QLatin1String("heif")
           || suffix == QLatin1String("avif");
}

QSemaphore &heifLimit() {
    // Separate processes, so several at once is fine and much faster scrolling
    // through an iPhone library.
    static QSemaphore limit(6);
    return limit;
}

QImage decodeHeif(const QString &path, int width) {
    const QString tool = probe::toolPath("ffmpeg");
    if (tool.isEmpty())
        return {};
    heifLimit().acquire();
    QProcess process;
    // No nice(): grid thumbs should win over background work while scrolling.
    process.start(tool, {"-nostdin", "-v", "error", "-threads", "1", "-i", path, "-map", "0:v:0", "-vf",
                         QStringLiteral("scale=%1:-2:flags=fast_bilinear").arg(width), "-frames:v", "1",
                         "-f", "image2pipe", "-c:v", "mjpeg", "-q:v", "5", "-"});
    const bool done = process.waitForFinished(15000);
    heifLimit().release();
    if (!done || process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0)
        return {};
    return QImage::fromData(process.readAllStandardOutput(), "JPG");
}

QImage decodeRaster(const QString &path, int width) {
    QImageReader reader(path);
    reader.setAutoTransform(true);
    QSize size = reader.size();
    const QSize requested(width, qMax(1, width * 3 / 4));
    if (size.isValid()) {
        const bool turned = reader.transformation() & QImageIOHandler::TransformationRotate90;
        const QSize upright = turned ? size.transposed() : size;
        // Fit the whole picture into the thumb (min), not a cover crop (max).
        const double scale = std::min(double(requested.width()) / upright.width(),
                                      double(requested.height()) / upright.height());
        if (scale < 1)
            reader.setScaledSize(size * scale);
    }
    return reader.read();
}

QImage decodePicture(const QString &path) {
    return heifLike(path) ? decodeHeif(path, thumbWidth) : decodeRaster(path, thumbWidth);
}

QString cacheFile(const QString &path) {
    const QString key = Positions::key(path);
    return key.isEmpty() ? QString() : thumbnails::cacheDirectory() + "/" + key + ".jpg";
}

void writeThumb(const QImage &image, const QString &cache) {
    if (!QDir().mkpath(thumbnails::cacheDirectory()))
        return;
    QSaveFile file(cache);
    if (!file.open(QIODevice::WriteOnly) || !image.save(&file, "JPG", 70) || !file.commit())
        return;
    static std::atomic_int writes{0};
    static QMutex pruning;
    if (writes++ % 48 == 0 && pruning.tryLock()) {
        frames::prunePreviewCache(thumbnails::cacheDirectory(), thumbnails::cacheLimit);
        pruning.unlock();
    }
}

class Response : public QQuickImageResponse, public QRunnable {
public:
    Response(const QString &path, const QSize &requested, int frame, std::shared_ptr<std::atomic_bool> stopping)
        : m_path(path), m_requested(requested), m_frame(frame), m_stopping(std::move(stopping)) {
        setAutoDelete(false);
    }
    QQuickTextureFactory *textureFactory() const override {
        return QQuickTextureFactory::textureFactoryForImage(m_image);
    }
    void cancel() override { m_cancelled = true; }
    void run() override {
        if (m_cancelled) {
            emit finished();
            return;
        }
        if (m_frame >= 0) {
            m_image = frames::filmstripFrame(m_path, m_frame, m_stopping.get());
            emit finished();
            return;
        }
        switch (playlist::kind(m_path)) {
        case playlist::Kind::Picture:
            if (!m_cancelled)
                m_image = thumbnails::picture(m_path, m_requested);
            break;
        case playlist::Kind::Video:
            m_image = frames::poster(m_path, m_stopping.get());
            if (!frames::filmstripTried(m_path))
                filmstrips().start([path = m_path, stopping = m_stopping] {
                    if (!frames::filmstripTried(path))
                        frames::makeFilmstrip(path, stopping.get());
                });
            break;
        default:
            break;
        }
        emit finished();
    }

private:
    QString m_path;
    QSize m_requested;
    int m_frame = -1;
    std::shared_ptr<std::atomic_bool> m_stopping;
    std::atomic_bool m_cancelled{false};
    QImage m_image;
};

}  // namespace

namespace thumbnails {

QString cacheDirectory() {
    return QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + "/omaview/thumbs";
}

QImage picture(const QString &path, const QSize &requested) {
    Q_UNUSED(requested);
    const QString cache = cacheFile(path);
    if (cache.isEmpty())
        return decodePicture(path);

    {
        QMutexLocker lock(&memoryLock());
        if (const QImage *hit = memoryThumbs().object(cache))
            return *hit;
    }

    QImage image(cache);
    if (!image.isNull()) {
        (void)::utime(QFile::encodeName(cache).constData(), nullptr);
        QMutexLocker lock(&memoryLock());
        memoryThumbs().insert(cache, new QImage(image), int(image.sizeInBytes() / 1024) + 1);
        return image;
    }

    image = decodePicture(path);
    if (image.isNull())
        return {};

    {
        QMutexLocker lock(&memoryLock());
        memoryThumbs().insert(cache, new QImage(image), int(image.sizeInBytes() / 1024) + 1);
    }
    // Return to the tile first; disk write can finish behind the scroll.
    const QImage toWrite = image;
    (void)QtConcurrent::run([toWrite, cache] { writeThumb(toWrite, cache); });
    return image;
}

}  // namespace thumbnails

ThumbnailProvider::ThumbnailProvider() {
    m_pool.setMaxThreadCount(qBound(6, QThread::idealThreadCount(), 12));
}

ThumbnailProvider::~ThumbnailProvider() {
    m_pool.clear();
    filmstrips().clear();
    *m_stopping = true;
    m_pool.waitForDone();
    filmstrips().waitForDone();
}

QQuickImageResponse *ThumbnailProvider::requestImageResponse(const QString &id, const QSize &requestedSize) {
    int frame = -1;
    QString path = id;
    if (path.startsWith(QLatin1String("frame/"))) {
        frame = path.section('/', 1, 1).toInt();
        path = path.section('/', 2);
    }
    path = path.section('/', 1);
    auto *response = new Response(QUrl::fromPercentEncoding(path.toUtf8()), requestedSize, frame, m_stopping);
    m_pool.start(response);
    return response;
}
