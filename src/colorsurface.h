#pragma once

#include <QColorSpace>
#include <QHash>
#include <QMutex>
#include <QObject>
#include <QPointer>
#include <QUrl>
#include <QWindow>
#include <memory>

struct wl_registry;
struct wp_color_manager_v1;
struct wp_color_management_surface_v1;
struct wp_image_description_v1;

// Switches the window's Wayland surface between Display P3 (when showing a
// wide-gamut picture) and sRGB (for sRGB pictures, the folder grid, and
// video), using wp_color_management_v1. Does nothing off Wayland or on a
// compositor without Display P3 support; in that case PictureProvider converts
// wide-gamut pictures down to sRGB instead.
class ColorSurface : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool wideGamut READ wideGamut WRITE setWideGamut NOTIFY wideGamutChanged)
    Q_PROPERTY(int catalogRevision READ catalogRevision NOTIFY catalogChanged)

public:
    // Thread-safe shared state written by PictureProvider's worker threads and
    // read by ColorSurface on the GUI thread. Entries stay for the session so
    // pictures served again from Qt's image cache never lose their color space.
    struct Catalog {
        QMutex lock;
        QHash<QString, bool> wideById;
        ColorSurface *owner = nullptr;

        void record(const QString &id, bool wideGamut);
    };

    explicit ColorSurface(QObject *parent = nullptr);
    ~ColorSurface() override;

    bool supportsDisplayP3() const { return m_displayP3 != nullptr; }
    // Exact color space matching the Wayland Display P3 surface description
    // (sRGB transfer when supported, or gamma 2.2 when only gamma22 is offered).
    QColorSpace displayP3ColorSpace() const { return m_displayP3Space; }
    QColorSpace activeColorSpace() const {
        return (m_wideGamut && m_displayP3) ? m_displayP3Space : QColorSpace(QColorSpace::SRgb);
    }
    bool wideGamut() const { return m_wideGamut; }
    void setWideGamut(bool wideGamut);
    int catalogRevision() const { return m_catalogRevision; }
    std::shared_ptr<Catalog> catalog() const { return m_catalog; }

    void setWindow(QWindow *window);

    void recordPicture(const QString &id, bool wideGamut);
    Q_INVOKABLE bool isWideGamut(const QUrl &source) const;

signals:
    void wideGamutChanged();
    void catalogChanged();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    struct Capabilities {
        wp_color_manager_v1 *manager = nullptr;
        bool parametric = false;
        bool displayP3 = false;
        bool perceptual = false;
        bool compoundPower24 = false;
        bool srgbTf = false;
        bool gamma22 = false;
        bool descReady = false;
    };

    void update();
    void release();
    void bumpCatalog();

    bool m_wideGamut = false;
    int m_catalogRevision = 0;
    QPointer<QWindow> m_window;

    Capabilities m_caps;
    QColorSpace m_displayP3Space;
    wp_color_manager_v1 *m_manager = nullptr;
    wp_image_description_v1 *m_displayP3 = nullptr;
    wp_color_management_surface_v1 *m_colorSurface = nullptr;
    void *m_surface = nullptr;

    std::shared_ptr<Catalog> m_catalog;
};
