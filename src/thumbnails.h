#pragma once

#include <QList>
#include <QMutex>
#include <QQuickAsyncImageProvider>
#include <QThreadPool>
#include <atomic>
#include <memory>

// image://thumbnail/<stamp>/<percent-encoded path>: a picture decoded small,
// or a video's poster frame, for the grid; image://thumbnail/frame/<n>/
// <stamp>/<path>, a video's nth preview frame. The stamp is when the file
// last changed. Off the GUI thread, several at a time.
class ThumbnailProvider : public QQuickAsyncImageProvider {
public:
    ThumbnailProvider();
    ~ThumbnailProvider() override;
    QQuickImageResponse *requestImageResponse(const QString &id, const QSize &requestedSize) override;

private:
    QThreadPool m_pool;
    QMutex m_lock;
    // Set as it goes, so the ffmpegs it started stop rather than outlive it.
    std::shared_ptr<std::atomic_bool> m_stopping = std::make_shared<std::atomic_bool>(false);
    QList<std::weak_ptr<std::atomic_bool>> m_active;
};

// image://picture/<revision>-<stamp>/<percent-encoded path>: decodes pictures
// whose format Qt's image plugins can't read (such as HEIC without
// kimageformats) on its own thread pool so the main view never queues behind
// grid thumbnails, cancelling any in-flight decode when stepped past or on quit.
class PictureProvider : public QQuickAsyncImageProvider {
public:
    PictureProvider();
    ~PictureProvider() override;
    QQuickImageResponse *requestImageResponse(const QString &id, const QSize &requestedSize) override;

private:
    QThreadPool m_pool;
    QMutex m_lock;
    bool m_stopping = false;
    QList<std::weak_ptr<std::atomic_bool>> m_active;
};
