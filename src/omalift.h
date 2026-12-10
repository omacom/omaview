#pragma once

#include <QByteArray>
#include <QImage>
#include <QList>
#include <QPointF>
#include <QPolygonF>
#include <QRect>
#include <QSize>
#include <QString>
#include <QStringList>
#include <functional>
#include <optional>

// Lifting a subject is the optional omalift command's work
// (github.com/yamz8/omalift): Omaview runs it as it runs wl-copy or ffprobe,
// and never links the model itself. Everything here blocks, so it is called
// off the GUI thread.
namespace omalift {

// One run of omalift, waited for.
struct Run {
    bool started = false;
    bool finished = false;   // it exited of its own accord, in time
    bool crashed = false;    // it ended on a signal
    bool cancelled = false;  // stopped by `stopped`
    bool tooLarge = false;   // wrote more than any answer is, and was stopped
    int exitCode = -1;
    QByteArray output;
    QByteArray error;
};

// Runs `program` (omalift, found on PATH, unless a test says otherwise)
// with `arguments`. `stopped` coming true kills it within about 50 ms, as
// does `timeoutMs` running out; either way it is waited for, so nothing is
// left behind. `idle` runs it at SCHED_IDLE, so reading a picture ahead of
// any press never slows anything else. What it writes, on both outputs,
// is held to `maxOutput`: past it, it is stopped as tooLarge.
Run run(const QString &program, const QStringList &arguments, const std::function<bool()> &stopped, int timeoutMs,
        bool idle = false, qint64 maxOutput = 1 << 20);

// What went wrong, as the window says it; the detail is for the log.
enum class Why { None, NotStarted, Crashed, TimedOut, Unreadable, Refused };
struct Failure {
    Why why = Why::None;
    QString detail;  // omalift's own last word, or what became of it
    explicit operator bool() const { return why != Why::None; }
};

// Why a run didn't do what was asked; none when it exited 0.
Failure failure(const Run &run);

// Whether omalift can lift here (`omalift --check`: on PATH, new enough to
// know --check, its model installed): empty when it can, otherwise why not,
// for the log.
QString unavailable(const QString &program);

// What omalift cut at a point: its box in the upright picture, its mask over
// that box (Format_Grayscale8, 255 inside), and its edge as closed loops in
// the picture's pixels.
struct Cut {
    QRect bounds;
    QImage mask;
    QList<QPolygonF> outline;
};

struct Answer {
    enum Outcome { Lifted, Nothing, Failed, Cancelled };
    Outcome outcome = Failed;
    Failure failure;  // when it failed; for Nothing, omalift's reason in detail
    Cut cut;
};

// Lifts at `at` (the upright picture's pixels) from the reading `reading`
// that `--save-reading` saved of the picture `path`, which is `size`
// upright; with no point, what the picture is framed round, held to
// omalift's own rules. An answer that isn't one (unreadable, the wrong size, outside the
// picture) is a failure, never a lift.
Answer lift(const QString &program, const QString &path, const QString &reading, QSize size,
            std::optional<QPointF> at, const std::function<bool()> &stopped, int timeoutMs);

}  // namespace omalift
