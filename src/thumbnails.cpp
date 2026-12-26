#include "thumbnails.h"

#include <QMutexLocker>
#include <QRunnable>
#include <QThread>
#include <QUrl>
#include <algorithm>

#include "frames.h"
#include "picture.h"
#include "playlist.h"

namespace {

QThreadPool &filmstrips() {
    static QThreadPool *pool = [] {
        auto *created = new QThreadPool;
        created->setMaxThreadCount(2);
        return created;
    }();
    return *pool;
}

QImage pictureThumbnail(const QString &path, const QSize &requested, const std::atomic_bool *cancelled) {
    return picture::load(path, 0, nullptr, cancelled, requested, /*lowPriority=*/true);
}

class Response : public QQuickImageResponse, public QRunnable {
public:
    Response(const QString &path, const QSize &requested, int frame, std::shared_ptr<std::atomic_bool> cancelled,
             std::shared_ptr<std::atomic_bool> stopping)
        : m_path(path),
          m_requested(requested),
          m_frame(frame),
          m_cancelled(std::move(cancelled)),
          m_stopping(std::move(stopping)) {
        setAutoDelete(false);
    }
    QQuickTextureFactory *textureFactory() const override {
        return QQuickTextureFactory::textureFactoryForImage(m_image);
    }
    // A tile scrolled away before or during decode: stops any running ffmpeg too.
    void cancel() override { *m_cancelled = true; }
    void run() override {
        if (*m_cancelled) {
            emit finished();
            return;
        }
        if (m_frame >= 0) {
            m_image = frames::filmstripFrame(m_path, m_frame, m_cancelled.get());
            emit finished();
            return;
        }
        switch (playlist::kind(m_path)) {
        case playlist::Kind::Picture:
            m_image = pictureThumbnail(m_path, m_requested, m_cancelled.get());
            break;
        case playlist::Kind::Video:
            m_image = frames::poster(m_path, m_cancelled.get());
            // Its preview frames are made behind it, a couple of videos at
            // a time, so they are there when it's picked.
            if (!*m_cancelled && !frames::filmstripTried(m_path))
                filmstrips().start([path = m_path, stopping = m_stopping] {
                    if (!*stopping && !frames::filmstripTried(path))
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
    std::shared_ptr<std::atomic_bool> m_cancelled;
    std::shared_ptr<std::atomic_bool> m_stopping;
    QImage m_image;
};

class PictureResponse : public QQuickImageResponse, public QRunnable {
public:
    PictureResponse(const QString &path, std::shared_ptr<std::atomic_bool> cancelled)
        : m_path(path), m_cancelled(std::move(cancelled)) {
        setAutoDelete(false);
    }
    QQuickTextureFactory *textureFactory() const override {
        return QQuickTextureFactory::textureFactoryForImage(m_image);
    }
    QString errorString() const override { return m_error; }
    void cancel() override { *m_cancelled = true; }
    void run() override {
        if (!*m_cancelled)
            m_image = picture::load(m_path, 0, &m_error, m_cancelled.get());
        if (m_image.isNull() && m_error.isEmpty())
            m_error = QStringLiteral("This picture could not be decoded.");
        emit finished();
    }

private:
    QString m_path;
    std::shared_ptr<std::atomic_bool> m_cancelled;
    QImage m_image;
    QString m_error;
};

}  // namespace

ThumbnailProvider::ThumbnailProvider() {
    m_pool.setMaxThreadCount(std::max(4, QThread::idealThreadCount()));
}

ThumbnailProvider::~ThumbnailProvider() {
    // What hasn't started is dropped, and the ffmpegs running are stopped.
    m_pool.clear();
    filmstrips().clear();
    {
        QMutexLocker locker(&m_lock);
        *m_stopping = true;
        for (const auto &entry : m_active)
            if (auto flag = entry.lock())
                *flag = true;
        m_active.clear();
    }
    m_pool.waitForDone();
    filmstrips().waitForDone();
}

QQuickImageResponse *ThumbnailProvider::requestImageResponse(const QString &id, const QSize &requestedSize) {
    int frame = -1;
    // [frame/<n>/]<when the file last changed>/<percent-encoded path>
    QString path = id;
    if (path.startsWith(QLatin1String("frame/"))) {
        frame = path.section('/', 1, 1).toInt();
        path = path.section('/', 2);
    }
    path = path.section('/', 1);
    auto cancelled = std::make_shared<std::atomic_bool>(false);
    {
        QMutexLocker locker(&m_lock);
        if (*m_stopping) {
            *cancelled = true;
        } else {
            m_active.removeIf([](const auto &entry) { return entry.expired(); });
            m_active << cancelled;
        }
    }
    auto *response =
        new Response(QUrl::fromPercentEncoding(path.toUtf8()), requestedSize, frame, std::move(cancelled), m_stopping);
    m_pool.start(response);
    return response;
}

PictureProvider::PictureProvider() {
    m_pool.setMaxThreadCount(std::clamp(QThread::idealThreadCount() / 2, 2, 4));
}

PictureProvider::~PictureProvider() {
    {
        QMutexLocker locker(&m_lock);
        m_stopping = true;
        for (const auto &entry : m_active)
            if (auto flag = entry.lock())
                *flag = true;
        m_active.clear();
    }
    m_pool.clear();
    m_pool.waitForDone();
}

QQuickImageResponse *PictureProvider::requestImageResponse(const QString &id, const QSize &requestedSize) {
    // Raster pictures in the main viewer have no sourceSize (zoom reaches 1:1),
    // so full resolution is always decoded here.
    Q_UNUSED(requestedSize);
    // <revision>-<stamp>/<percent-encoded path>
    const QString path = QUrl::fromPercentEncoding(id.section('/', 1).toUtf8());
    auto cancelled = std::make_shared<std::atomic_bool>(false);
    {
        QMutexLocker locker(&m_lock);
        if (m_stopping) {
            *cancelled = true;
        } else {
            m_active.removeIf([](const auto &entry) { return entry.expired(); });
            m_active << cancelled;
        }
    }
    auto *response = new PictureResponse(path, std::move(cancelled));
    m_pool.start(response);
    return response;
}
