#include "pictureprovider.h"

#include <QImageReader>
#include <QRunnable>
#include <QThread>
#include <QUrl>
#include <atomic>

#include "picture.h"

namespace {

class PictureResponse : public QQuickImageResponse, public QRunnable {
public:
    PictureResponse(QString id, QString path, std::shared_ptr<ColorSurface::Catalog> catalog,
                    QColorSpace displayP3Space)
        : m_id(std::move(id)),
          m_path(std::move(path)),
          m_catalog(std::move(catalog)),
          m_displayP3Space(std::move(displayP3Space)) {
        setAutoDelete(false);
    }

    QQuickTextureFactory *textureFactory() const override {
        return m_image.isNull() ? nullptr : QQuickTextureFactory::textureFactoryForImage(m_image);
    }

    QString errorString() const override { return m_error; }

    void cancel() override { m_cancelled = true; }

    void run() override {
        if (m_cancelled) {
            emit finished();
            return;
        }
        QImageReader reader(m_path);
        reader.setAutoTransform(true);
        QImage image = reader.read();
        if (image.isNull()) {
            m_error = reader.errorString();
            if (m_error.isEmpty())
                m_error = QStringLiteral("Failed to decode picture");
            emit finished();
            return;
        }
        const QColorSpace source = picture::colorSpaceFor(image, m_path);
        const bool wide = m_displayP3Space.isValid() && picture::isWideGamut(source);
        const QColorSpace target = wide ? m_displayP3Space : QColorSpace(QColorSpace::SRgb);
        m_image = picture::toDisplayColorSpace(std::move(image), m_path, target);
        if (m_catalog)
            m_catalog->record(m_id, wide);
        emit finished();
    }

private:
    QString m_id;
    QString m_path;
    std::shared_ptr<ColorSurface::Catalog> m_catalog;
    QColorSpace m_displayP3Space;
    std::atomic_bool m_cancelled{false};
    QImage m_image;
    QString m_error;
};

}  // namespace

PictureProvider::PictureProvider(ColorSurface *colorSurface)
    : m_catalog(colorSurface ? colorSurface->catalog() : nullptr),
      m_displayP3Space(colorSurface ? colorSurface->displayP3ColorSpace() : QColorSpace()) {
    m_pool.setMaxThreadCount(std::max(2, std::min(4, QThread::idealThreadCount())));
}

PictureProvider::~PictureProvider() {
    m_pool.clear();
    m_pool.waitForDone();
}

QQuickImageResponse *PictureProvider::requestImageResponse(const QString &id, const QSize &) {
    // <revision>/<percent-encoded path>
    const QString encoded = id.section('/', 1);
    const QString path = QUrl::fromPercentEncoding(encoded.toUtf8());
    auto *response = new PictureResponse(id, path, m_catalog, m_displayP3Space);
    m_pool.start(response);
    return response;
}
