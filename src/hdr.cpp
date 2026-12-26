#include "hdr.h"

#include <QScopeGuard>
#include <QtConcurrent/QtConcurrentMap>
#include <QThreadPool>
#include <vector>
#include <numeric>
#include <array>
#include <optional>

extern "C" {
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
}

namespace {

using F = QVideoFrameFormat;

// Sample the same curve as frame export once per input colour description,
// instead of running floating-point filters on every pixel of every frame.
constexpr int side = 65; // 10-bit Y, U and V sampled every 16 codes, including the upper endpoint
struct Cube {
    F::ColorTransfer transfer;
    F::ColorSpace space;
    F::ColorRange range;
    std::vector<quint64> colors;

    explicit Cube(const F &format)
        : transfer(format.colorTransfer()), space(format.colorSpace()), range(format.colorRange()) {
        AVFilterGraph *graph = avfilter_graph_alloc();
        AVFrame *src = av_frame_alloc(), *dst = av_frame_alloc();
        const auto cleanup = qScopeGuard([&] {
            av_frame_free(&src);
            av_frame_free(&dst);
            avfilter_graph_free(&graph);
        });
        if (!graph || !src || !dst)
            return;
        src->width = side * side;
        src->height = side;
        src->format = AV_PIX_FMT_YUV444P10;
        src->color_range = range == F::ColorRange_Full ? AVCOL_RANGE_JPEG : AVCOL_RANGE_MPEG;
        src->colorspace = space == F::ColorSpace_BT709 ? AVCOL_SPC_BT709 : AVCOL_SPC_BT2020_NCL;
        src->color_primaries = space == F::ColorSpace_BT709 ? AVCOL_PRI_BT709 : AVCOL_PRI_BT2020;
        src->color_trc = transfer == F::ColorTransfer_STD_B67 ? AVCOL_TRC_ARIB_STD_B67 : AVCOL_TRC_SMPTE2084;
        if (av_frame_get_buffer(src, 0) < 0)
            return;
        for (int v = 0; v < side; ++v) {
            for (int x = 0; x < side * side; ++x) {
                const int codes[] = {x % side, x / side, v};
                for (int i = 0; i < 3; ++i)
                    reinterpret_cast<quint16 *>(src->data[i] + v * src->linesize[i])[x] = std::min(1023, codes[i] * 16);
            }
        }
        const QByteArray filters = "buffer=video_size=" + QByteArray::number(src->width) + "x"
            + QByteArray::number(src->height) + ":pix_fmt=" + QByteArray::number(src->format)
            + ":colorspace=" + QByteArray::number(src->colorspace) + ":range=" + QByteArray::number(src->color_range)
            + ":time_base=1/1:pixel_aspect=1/1," + hdr::toSdr + ",format=bgra,buffersink";
        if (avfilter_graph_parse_ptr(graph, filters.constData(), nullptr, nullptr, nullptr) < 0
            || avfilter_graph_config(graph, nullptr) < 0)
            return;
        AVFilterContext *source = nullptr, *sink = nullptr;
        for (unsigned i = 0; i < graph->nb_filters; ++i) {
            auto *filter = graph->filters[i];
            if (filter->filter == avfilter_get_by_name("buffer"))
                source = filter;
            if (filter->filter == avfilter_get_by_name("buffersink"))
                sink = filter;
        }
        if (!source || !sink || av_buffersrc_add_frame(source, src) < 0 || av_buffersink_get_frame(sink, dst) < 0)
            return;

        colors.reserve(side * side * side);
        for (int row = 0; row < dst->height; ++row) {
            const auto *p = dst->data[0] + row * dst->linesize[0];
            for (int x = 0; x < dst->width; ++x, p += 4)
                colors.push_back(p[0] | (quint64(p[1]) << 20) | (quint64(p[2]) << 40));
        }
    }

    QRgb sample(int y, int u, int v) const {
        // Trilinear interpolation. Each channel has 8 bits plus 12 for the
        // three 4-bit weights, so the channels cannot carry into each other.
        const auto *p = colors.data() + (y >> 4) + side * ((u >> 4) + side * (v >> 4));
        y &= 15;
        u &= 15;
        v &= 15;
        auto at = [=](int i) { return p[i] * (16 - y) + p[i + 1] * y; };
        auto plane = [=](int i) { return at(i) * (16 - u) + at(i + side) * u; };
        const quint64 rgb = plane(0) * (16 - v) + plane(side * side) * v;
        return qRgb((rgb >> 52) & 255, (rgb >> 32) & 255, (rgb >> 12) & 255);
    }
};

}  // namespace

bool hdr::needsConversion(const QVideoFrame &frame) {
    const auto transfer = frame.surfaceFormat().colorTransfer();
    return transfer == F::ColorTransfer_STD_B67 || transfer == F::ColorTransfer_ST2084;
}

QVideoFrame hdr::forSdr(const QVideoFrame &frame, int displayEdge) {
    if (!needsConversion(frame))
        return frame;
    const auto format = frame.surfaceFormat();
    const auto pixel = frame.pixelFormat();
    if (pixel != F::Format_P010 && pixel != F::Format_YUV420P10)
        return frame;
    thread_local std::optional<Cube> cache;
    if (!cache || cache->transfer != format.colorTransfer() || cache->space != format.colorSpace()
        || cache->range != format.colorRange())
        cache.emplace(format);
    const Cube &cube = *cache;
    QVideoFrame input = frame;
    if (cube.colors.empty() || !input.map(QVideoFrame::ReadOnly))
        return frame;
    const auto unmap = qScopeGuard([&] { input.unmap(); });
    // When a 4K frame fits a 1080p screen, average each 2x2 luma block
    // using its single chroma sample. Exports always use the full size.
    const bool half = displayEdge > 0 && std::max(frame.width(), frame.height()) >= 2 * displayEdge
        && frame.width() % 2 == 0 && frame.height() % 2 == 0 && format.viewport() == QRect(QPoint(), frame.size());
    F target(half ? frame.size() / 2 : frame.size(), F::Format_BGRA8888);
    target.setColorRange(F::ColorRange_Full);
    target.setColorSpace(F::ColorSpace_BT709);
    target.setRotation(format.rotation());
    target.setMirrored(format.isMirrored());
    target.setScanLineDirection(format.scanLineDirection());
    if (!half)
        target.setViewport(format.viewport());
    target.setStreamFrameRate(format.streamFrameRate());
    QVideoFrame output(target);
    if (!output.map(QVideoFrame::WriteOnly))
        return frame;
    const int stride = output.bytesPerLine(0);
    auto *data = output.bits(0);
    const int width = output.width(), height = output.height();
    const bool packed = pixel == F::Format_P010;
    const auto *luma = input.bits(0), *u = input.bits(1), *v = packed ? nullptr : input.bits(2);
    const int ys = input.bytesPerLine(0), us = input.bytesPerLine(1), vs = packed ? 0 : input.bytesPerLine(2);
    // Poster and subtitle workers can be waiting on external commands.
    // Keep playback independent of their pool.
    static QThreadPool pool;
    std::array<int, 16> bands;
    std::iota(bands.begin(), bands.end(), 0);
    QtConcurrent::blockingMap(&pool, bands, [&](int band) {
        for (int row = height * band / 16; row < height * (band + 1) / 16; ++row) {
            const int line = half ? row * 2 : row;
            const auto *yy = reinterpret_cast<const quint16 *>(luma + line * ys);
            const auto *uu = reinterpret_cast<const quint16 *>(u + line / 2 * us);
            const auto *vv = packed ? nullptr : reinterpret_cast<const quint16 *>(v + line / 2 * vs);
            auto *out = reinterpret_cast<QRgb *>(data + row * stride);
            if (half) {
                const auto *next = reinterpret_cast<const quint16 *>(luma + (line + 1) * ys);
                for (int x = 0; x < width; ++x) {
                    const int i = 2 * x;
                    const int sum = yy[i] + yy[i + 1] + next[i] + next[i + 1];
                    out[x] = packed ? cube.sample(sum >> 8, uu[i] >> 6, uu[i + 1] >> 6)
                                    : cube.sample((sum >> 2) & 1023, uu[x] & 1023, vv[x] & 1023);
                }
                continue;
            }
            // P010 stores the ten bits at the high end of each word,
            // planar YUV420P10 at the low end. Two pixels share chroma.
            for (int x = 0; x < width; x += 2) {
                const int cb = packed ? uu[x] >> 6 : uu[x / 2] & 1023;
                const int cr = packed ? uu[x + 1] >> 6 : vv[x / 2] & 1023;
                out[x] = cube.sample(packed ? yy[x] >> 6 : yy[x] & 1023, cb, cr);
                if (x + 1 < width)
                    out[x + 1] = cube.sample(packed ? yy[x + 1] >> 6 : yy[x + 1] & 1023, cb, cr);
            }
        }
    });
    output.unmap();
    output.setRotation(frame.rotation());
    output.setMirrored(frame.mirrored());
    output.setStartTime(frame.startTime());
    output.setEndTime(frame.endTime());
    return output;
}
