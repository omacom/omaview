#pragma once

#include <QString>

namespace video {

// The DRM render node behind Qt Quick's EGL display, if it reports one.
QString displayRenderNode();
// Whether importing the default VA-API decoder's surfaces risks an amdgpu abort.
bool needsFrameCopy(const QString &displayNode, const QString &drmClass = "/sys/class/drm");

}  // namespace video
