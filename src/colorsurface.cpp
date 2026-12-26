#include "colorsurface.h"

#include <QGuiApplication>
#include <QMetaObject>
#include <QPlatformSurfaceEvent>
#include <algorithm>
#include <cstring>

#ifdef OMAVIEW_HAVE_WAYLAND_COLOR_MANAGEMENT
#include <wayland-client.h>

// Same single private header inhibit.cpp uses: Qt hands out a window's
// wl_surface only through QPlatformNativeInterface (a virtual call, not a link
// against Qt's private symbols).
#include <qpa/qplatformnativeinterface.h>

#include "color-management-v1-client-protocol.h"
#endif

namespace {

#ifdef OMAVIEW_HAVE_WAYLAND_COLOR_MANAGEMENT

void flushWayland() {
    if (auto *wayland = qGuiApp ? qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>() : nullptr;
        wayland && wayland->display())
        wl_display_flush(wayland->display());
}

#endif

QString pictureKey(const QString &id) {
    return id.section('/', 0, 0) + '/' + QUrl::fromPercentEncoding(id.section('/', 1).toUtf8());
}

QString pictureKeyFromUrl(const QUrl &source) {
    if (source.scheme() != QLatin1String("image") || source.host() != QLatin1String("picture"))
        return {};
    QString id = source.path(QUrl::FullyEncoded);
    if (id.startsWith('/'))
        id.remove(0, 1);
    return id.isEmpty() ? QString() : pictureKey(id);
}

}  // namespace

void ColorSurface::Catalog::record(const QString &id, bool wideGamut) {
    const QString key = pictureKey(id);
    QMutexLocker locker(&lock);
    const auto it = wideById.constFind(key);
    const bool changed = (it == wideById.constEnd() || it.value() != wideGamut);
    if (changed)
        wideById.insert(key, wideGamut);
    // Posted while holding `lock`, so ~ColorSurface() cannot tear down `owner`
    // concurrently with invokeMethod().
    if (changed && owner)
        QMetaObject::invokeMethod(owner, &ColorSurface::bumpCatalog, Qt::QueuedConnection);
}

ColorSurface::ColorSurface(QObject *parent) : QObject(parent), m_catalog(std::make_shared<Catalog>()) {
    m_catalog->owner = this;
#ifdef OMAVIEW_HAVE_WAYLAND_COLOR_MANAGEMENT
    auto *wayland = qGuiApp ? qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>() : nullptr;
    if (!wayland || !wayland->display())
        return;
    wl_display *display = wayland->display();
    wl_event_queue *queue = wl_display_create_queue(display);
    if (!queue)
        return;
    auto *wrapper = static_cast<wl_display *>(wl_proxy_create_wrapper(display));
    if (!wrapper) {
        wl_event_queue_destroy(queue);
        return;
    }
    wl_proxy_set_queue(reinterpret_cast<wl_proxy *>(wrapper), queue);
    wl_registry *registry = wl_display_get_registry(wrapper);
    wl_proxy_wrapper_destroy(wrapper);
    if (registry) {
        static const wp_color_manager_v1_listener managerListener = {
            [](void *data, wp_color_manager_v1 *, uint32_t intent) {
                if (intent == WP_COLOR_MANAGER_V1_RENDER_INTENT_PERCEPTUAL)
                    static_cast<Capabilities *>(data)->perceptual = true;
            },
            [](void *data, wp_color_manager_v1 *, uint32_t feature) {
                if (feature == WP_COLOR_MANAGER_V1_FEATURE_PARAMETRIC)
                    static_cast<Capabilities *>(data)->parametric = true;
            },
            [](void *data, wp_color_manager_v1 *, uint32_t tf) {
                auto *c = static_cast<Capabilities *>(data);
#ifdef WP_COLOR_MANAGER_V1_TRANSFER_FUNCTION_COMPOUND_POWER_2_4_SINCE_VERSION
                if (tf == WP_COLOR_MANAGER_V1_TRANSFER_FUNCTION_COMPOUND_POWER_2_4)
                    c->compoundPower24 = true;
#endif
                if (tf == WP_COLOR_MANAGER_V1_TRANSFER_FUNCTION_SRGB)
                    c->srgbTf = true;
                else if (tf == WP_COLOR_MANAGER_V1_TRANSFER_FUNCTION_GAMMA22)
                    c->gamma22 = true;
            },
            [](void *data, wp_color_manager_v1 *, uint32_t primaries) {
                if (primaries == WP_COLOR_MANAGER_V1_PRIMARIES_DISPLAY_P3)
                    static_cast<Capabilities *>(data)->displayP3 = true;
            },
            [](void *, wp_color_manager_v1 *) {},
        };
        static const wp_image_description_v1_listener descListener = [] {
            wp_image_description_v1_listener l{};
            l.failed = [](void *data, wp_image_description_v1 *, uint32_t, const char *) {
                static_cast<Capabilities *>(data)->descReady = false;
            };
            l.ready = [](void *data, wp_image_description_v1 *, uint32_t) {
                static_cast<Capabilities *>(data)->descReady = true;
            };
#ifdef WP_IMAGE_DESCRIPTION_V1_READY2_SINCE_VERSION
            l.ready2 = [](void *data, wp_image_description_v1 *, uint32_t, uint32_t) {
                static_cast<Capabilities *>(data)->descReady = true;
            };
#endif
            return l;
        }();
        static const wl_registry_listener registryListener = {
            [](void *data, wl_registry *reg, uint32_t name, const char *interface, uint32_t version) {
                auto *c = static_cast<Capabilities *>(data);
                if (std::strcmp(interface, wp_color_manager_v1_interface.name) == 0 && !c->manager) {
#ifdef WP_COLOR_MANAGER_V1_TRANSFER_FUNCTION_COMPOUND_POWER_2_4_SINCE_VERSION
                    const uint32_t want = std::min(version, 2u);
#else
                    const uint32_t want = std::min(version, 1u);
#endif
                    c->manager = static_cast<wp_color_manager_v1 *>(
                        wl_registry_bind(reg, name, &wp_color_manager_v1_interface, want));
                    if (c->manager)
                        wp_color_manager_v1_add_listener(c->manager, &managerListener, c);
                }
            },
            [](void *, wl_registry *, uint32_t) {},
        };

        // Pass &m_caps (a member outliving the Wayland proxies) as user_data.
        wl_registry_add_listener(registry, &registryListener, &m_caps);
        wl_display_roundtrip_queue(display, queue);
        if (m_caps.manager) {
            // Second roundtrip collects the manager's advertised features,
            // primaries, transfer functions, and intents.
            wl_display_roundtrip_queue(display, queue);
            uint32_t tf = 0;
            QColorSpace targetSpace;
            if (m_caps.parametric && m_caps.displayP3 && m_caps.perceptual) {
                // Prefer the IEC 61966-2-1 sRGB transfer curve to match
                // QColorSpace::DisplayP3 without re-encoding; if the
                // compositor only offers gamma 2.2, match both surface and
                // pixel conversion to gamma 2.2 so shadows stay accurate.
#ifdef WP_COLOR_MANAGER_V1_TRANSFER_FUNCTION_COMPOUND_POWER_2_4_SINCE_VERSION
                if (m_caps.compoundPower24) {
                    tf = WP_COLOR_MANAGER_V1_TRANSFER_FUNCTION_COMPOUND_POWER_2_4;
                    targetSpace = QColorSpace::DisplayP3;
                } else
#endif
                if (m_caps.srgbTf) {
                    tf = WP_COLOR_MANAGER_V1_TRANSFER_FUNCTION_SRGB;
                    targetSpace = QColorSpace::DisplayP3;
                } else if (m_caps.gamma22) {
                    tf = WP_COLOR_MANAGER_V1_TRANSFER_FUNCTION_GAMMA22;
                    targetSpace = QColorSpace(QColorSpace::Primaries::DciP3D65, 2.2f);
                }
            }
            if (tf != 0) {
                auto *creator = wp_color_manager_v1_create_parametric_creator(m_caps.manager);
                if (creator) {
                    wp_image_description_creator_params_v1_set_primaries_named(
                        creator, WP_COLOR_MANAGER_V1_PRIMARIES_DISPLAY_P3);
                    wp_image_description_creator_params_v1_set_tf_named(creator, tf);
                    wp_image_description_v1 *desc = wp_image_description_creator_params_v1_create(creator);
                    if (desc) {
                        wp_image_description_v1_add_listener(desc, &descListener, &m_caps);
                        wl_display_roundtrip_queue(display, queue);
                        if (m_caps.descReady) {
                            wl_proxy_set_queue(reinterpret_cast<wl_proxy *>(desc), nullptr);
                            m_displayP3 = desc;
                            m_displayP3Space = targetSpace;
                        } else {
                            wp_image_description_v1_destroy(desc);
                        }
                    }
                }
            }
            if (m_displayP3) {
                wl_proxy_set_queue(reinterpret_cast<wl_proxy *>(m_caps.manager), nullptr);
                m_manager = m_caps.manager;
            } else {
                wp_color_manager_v1_destroy(m_caps.manager);
                m_caps.manager = nullptr;
            }
        }
        wl_registry_destroy(registry);
    }
    wl_event_queue_destroy(queue);
#endif
}

ColorSurface::~ColorSurface() {
    {
        QMutexLocker locker(&m_catalog->lock);
        m_catalog->owner = nullptr;
    }
    if (m_window)
        m_window->removeEventFilter(this);
    release();
#ifdef OMAVIEW_HAVE_WAYLAND_COLOR_MANAGEMENT
    if (m_displayP3)
        wp_image_description_v1_destroy(m_displayP3);
    if (m_manager)
        wp_color_manager_v1_destroy(m_manager);
    if (m_displayP3 || m_manager)
        flushWayland();
#endif
}

void ColorSurface::setWideGamut(bool wideGamut) {
    if (m_wideGamut == wideGamut)
        return;
    m_wideGamut = wideGamut;
    update();
    emit wideGamutChanged();
}

void ColorSurface::setWindow(QWindow *window) {
    if (m_window == window)
        return;
    if (m_window) {
        m_window->removeEventFilter(this);
        disconnect(m_window, nullptr, this, nullptr);
    }
    release();
    m_window = window;
    if (m_window) {
        m_window->installEventFilter(this);
        connect(m_window, &QWindow::visibleChanged, this, [this] {
            release();
            update();
        });
    }
    update();
}

void ColorSurface::recordPicture(const QString &id, bool wideGamut) {
    m_catalog->record(id, wideGamut);
}

void ColorSurface::bumpCatalog() {
    ++m_catalogRevision;
    emit catalogChanged();
}

bool ColorSurface::isWideGamut(const QUrl &source) const {
    const QString key = pictureKeyFromUrl(source);
    if (key.isEmpty())
        return false;
    QMutexLocker locker(&m_catalog->lock);
    return m_catalog->wideById.value(key, false);
}

bool ColorSurface::eventFilter(QObject *watched, QEvent *event) {
    if (watched == m_window && event->type() == QEvent::PlatformSurface) {
        const auto type = static_cast<QPlatformSurfaceEvent *>(event)->surfaceEventType();
        if (type == QPlatformSurfaceEvent::SurfaceAboutToBeDestroyed)
            release();
        else if (type == QPlatformSurfaceEvent::SurfaceCreated)
            update();
    }
    return QObject::eventFilter(watched, event);
}

void ColorSurface::release() {
#ifdef OMAVIEW_HAVE_WAYLAND_COLOR_MANAGEMENT
    if (m_colorSurface) {
        wp_color_management_surface_v1_destroy(m_colorSurface);
        m_colorSurface = nullptr;
        flushWayland();
        if (m_window && m_window->isVisible())
            m_window->requestUpdate();
    }
#endif
    m_surface = nullptr;
}

void ColorSurface::update() {
#ifdef OMAVIEW_HAVE_WAYLAND_COLOR_MANAGEMENT
    if (!m_wideGamut || !m_manager || !m_displayP3 || !m_window || !m_window->isVisible()) {
        release();
        return;
    }
    auto *native = QGuiApplication::platformNativeInterface();
    void *surface = native ? native->nativeResourceForWindow("surface", m_window) : nullptr;
    if (surface == m_surface && m_colorSurface)
        return;
    release();
    if (!surface)
        return;
    m_colorSurface = wp_color_manager_v1_get_surface(m_manager, static_cast<wl_surface *>(surface));
    if (!m_colorSurface)
        return;
    wp_color_management_surface_v1_set_image_description(
        m_colorSurface, m_displayP3, WP_COLOR_MANAGER_V1_RENDER_INTENT_PERCEPTUAL);
    m_surface = surface;
    flushWayland();
    m_window->requestUpdate();
#endif
}
