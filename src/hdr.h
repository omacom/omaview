#pragma once

#include <QVideoFrame>

namespace hdr {

// Decode to linear light at the HDR reference white, compress highlights
// and encode for an sRGB display. Use the same curve for playback and PNGs.
inline constexpr auto toSdr = "zscale=t=linear:npl=203:p=bt709,format=gbrpf32le,"
                              "tonemap=tonemap=mobius:desat=0,"
                              "zscale=t=iec61966-2-1:m=bt709:p=bt709:r=full";

bool needsConversion(const QVideoFrame &frame);
QVideoFrame forSdr(const QVideoFrame &frame, int displayEdge = 0);

}  // namespace hdr
