#include "videotextures.h"

#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QQuickWindow>
#include <qpa/qplatformnativeinterface.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>

namespace video {

QString displayRenderNode() {
    if (QQuickWindow::graphicsApi() != QSGRendererInterface::OpenGL)
        return {};
    // A folder can start the player before its window shows, so ask the
    // platform for the display rather than waiting for a current GL context.
    auto *native = QGuiApplication::platformNativeInterface();
    EGLDisplay display = native ? native->nativeResourceForIntegration("egldisplay") : nullptr;
    if (!display)
        return {};
    auto queryDisplay = reinterpret_cast<PFNEGLQUERYDISPLAYATTRIBEXTPROC>(
        eglGetProcAddress("eglQueryDisplayAttribEXT"));
    auto queryDevice = reinterpret_cast<PFNEGLQUERYDEVICESTRINGEXTPROC>(
        eglGetProcAddress("eglQueryDeviceStringEXT"));
    EGLAttrib device = 0;
    if (!queryDisplay || !queryDevice || !queryDisplay(display, EGL_DEVICE_EXT, &device) || !device)
        return {};
    const char *node = queryDevice(reinterpret_cast<EGLDeviceEXT>(device), EGL_DRM_RENDER_NODE_FILE_EXT);
    return node ? QString::fromLocal8Bit(node) : QString();
}

bool needsFrameCopy(const QString &displayNode, const QString &drmClass) {
    const QFileInfo display(displayNode);
    const auto driver = [&](const QFileInfo &node) {
        return QFileInfo(drmClass + "/" + node.fileName() + "/device/driver").symLinkTarget().section('/', -1);
    };
    if (displayNode.isEmpty() || !display.exists() || driver(display) != "amdgpu")
        return false;

    // Qt asks FFmpeg for the default VA-API device. FFmpeg tries renderD128
    // through renderD135 in order, skipping missing nodes and vgem.
    for (int n = 128; n < 136; ++n) {
        const QFileInfo node(display.dir(), QString("renderD%1").arg(n));
        if (!node.exists())
            continue;
        if (node.fileName() == display.fileName() || !node.isReadable() || !node.isWritable())
            return false;
        const QString name = driver(node);
        if (name != "vgem")
            return name == "amdgpu";
    }
    return false;
}

}  // namespace video
