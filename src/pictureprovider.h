#pragma once

#include <QColorSpace>
#include <QQuickAsyncImageProvider>
#include <QThreadPool>
#include <memory>

#include "colorsurface.h"

// image://picture/<revision>/<percent-encoded path>: decodes a local raster
// picture off the GUI thread, honors PNG 3rd Edition cICP and embedded ICC
// profiles, and converts to the compositor's Display P3 color space (when
// supported and the picture is wide-gamut) or sRGB.
class PictureProvider : public QQuickAsyncImageProvider {
public:
    explicit PictureProvider(ColorSurface *colorSurface = nullptr);
    ~PictureProvider() override;
    QQuickImageResponse *requestImageResponse(const QString &id, const QSize &requestedSize) override;

private:
    std::shared_ptr<ColorSurface::Catalog> m_catalog;
    QColorSpace m_displayP3Space;
    QThreadPool m_pool;
};
