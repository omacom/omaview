#include "omalift.h"

#include <QDeadlineTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <algorithm>

#ifdef Q_OS_LINUX
#include <sched.h>
#endif

namespace omalift {

Run run(const QString &program, const QStringList &arguments, const std::function<bool()> &stopped, int timeoutMs,
        bool idle, qint64 maxOutput) {
    Run result;
    QProcess process;
    process.setProcessChannelMode(QProcess::SeparateChannels);
#ifdef Q_OS_LINUX
    // In the child, before omalift starts: its threads inherit the policy,
    // and an unprivileged process can't raise itself back, so a reading
    // wanted now is a new process at normal priority.
    if (idle)
        process.setChildProcessModifier([] {
            const sched_param none{};
            (void)sched_setscheduler(0, SCHED_IDLE, &none);
        });
#else
    Q_UNUSED(idle);
#endif
    process.start(program, arguments);
    if (!process.waitForStarted(5000)) {
        result.error = process.errorString().toUtf8();
        return result;
    }
    result.started = true;
    process.closeWriteChannel();
    const QDeadlineTimer deadline(timeoutMs);
    const auto stop = [&] { return stopped && stopped(); };
    while (process.state() != QProcess::NotRunning && !deadline.hasExpired() && !stop()) {
        process.waitForReadyRead(int(std::clamp<qint64>(deadline.remainingTime(), 1, 50)));
        result.output += process.readAllStandardOutput();
        result.error += process.readAllStandardError();
        // Both count: a lift's JSON, with its edge, can be large, and a run
        // that writes without end, on either, is stopped.
        if (result.output.size() + result.error.size() > maxOutput) {
            result.tooLarge = true;
            break;
        }
    }
    if (process.state() != QProcess::NotRunning) {
        result.cancelled = stop();
        process.kill();
        process.waitForFinished(2000);
        return result;
    }
    result.output += process.readAllStandardOutput();
    result.error += process.readAllStandardError();
    if (process.exitStatus() != QProcess::NormalExit) {
        result.crashed = true;
        return result;
    }
    result.finished = true;
    result.exitCode = process.exitCode();
    return result;
}

namespace {

// omalift's last word on standard error: a library's warning before it isn't
// the reason, and the usage follows only a command line it couldn't use.
QString lastWord(const Run &run) {
    const QList<QByteArray> lines = run.error.split('\n');
    for (auto line = lines.crbegin(); line != lines.crend(); ++line) {
        // The usage's own lines, and its continuation, indented.
        if (line->startsWith(' '))
            continue;
        const QString text = QString::fromUtf8(*line).trimmed();
        if (!text.isEmpty() && !text.startsWith(QLatin1String("Usage:")))
            return text;
    }
    return QStringLiteral("exit %1").arg(run.exitCode);
}

}  // namespace

Failure failure(const Run &run) {
    if (!run.started)
        return {Why::NotStarted, QString::fromUtf8(run.error).trimmed()};
    if (run.tooLarge)
        return {Why::Unreadable, QStringLiteral("wrote more than an answer is")};
    if (run.crashed)
        return {Why::Crashed, QStringLiteral("crashed")};
    if (!run.finished)
        return {Why::TimedOut, QStringLiteral("did not finish in time")};
    if (run.exitCode != 0)
        return {Why::Refused, lastWord(run)};
    return {};
}

QString unavailable(const QString &program) {
    const Run checked = run(program, {QStringLiteral("--check")}, nullptr, 3000);
    if (!checked.started)
        return QStringLiteral("not installed");
    if (checked.finished && checked.exitCode == 0)
        return {};
    // 2 is a command line it can't use: an omalift from before --check.
    if (checked.finished && checked.exitCode == 2)
        return QStringLiteral("too old: it has no --check");
    return failure(checked).detail;
}

namespace {

QRect box(const QJsonValue &value) {
    const QJsonObject o = value.toObject();
    if (!o.value("x").isDouble() || !o.value("y").isDouble() || !o.value("width").isDouble()
        || !o.value("height").isDouble())
        return {};
    return QRect(o.value("x").toInt(), o.value("y").toInt(), o.value("width").toInt(), o.value("height").toInt());
}

QList<QPolygonF> loops(const QJsonValue &value) {
    QList<QPolygonF> all;
    for (const QJsonValue &loop : value.toArray()) {
        const QJsonArray flat = loop.toArray();
        QPolygonF points;
        for (qsizetype k = 0; k + 1 < flat.size(); k += 2)
            points << QPointF(flat.at(k).toDouble(), flat.at(k + 1).toDouble());
        if (points.size() >= 3)
            all << points;
    }
    return all;
}

// The JSON omalift wrote to standard error, after anything a library said
// first.
QJsonObject report(const QByteArray &error) {
    const qsizetype start = error.startsWith('{') ? 0 : error.indexOf("\n{");
    if (start < 0)
        return {};
    return QJsonDocument::fromJson(error.mid(start)).object();
}

}  // namespace

Answer lift(const QString &program, const QString &path, const QString &reading, QSize size,
            std::optional<QPointF> at, const std::function<bool()> &stopped, int timeoutMs) {
    Answer answer;
    QStringList arguments{path, QStringLiteral("--reading"), reading};
    if (at) {
        // Two decimals round a press on the last sliver of the right or
        // bottom edge up to the picture's size, which lies outside it.
        const double x = std::clamp(at->x(), 0.0, std::max(0.0, size.width() - 0.01));
        const double y = std::clamp(at->y(), 0.0, std::max(0.0, size.height() - 0.01));
        arguments << QStringLiteral("--at") << QStringLiteral("%1,%2").arg(x, 0, 'f', 2).arg(y, 0, 'f', 2);
    }
    arguments << QStringLiteral("--mask") << QStringLiteral("--json") << QStringLiteral("--outline")
              << QStringLiteral("-o") << QStringLiteral("-");
    // A mask of the whole picture at most, an edge round every pixel of it,
    // and their overhead.
    const qint64 most = 2 * qint64(size.width()) * size.height() + (4 << 20);
    const Run done = run(program, arguments, stopped, timeoutMs, false, most);
    if (done.cancelled) {
        answer.outcome = Answer::Cancelled;
        return answer;
    }
    // 0 lifted, 1 nothing there; anything else is omalift failing.
    if (done.finished && done.exitCode == 1) {
        answer.outcome = Answer::Nothing;
        answer.failure.detail = report(done.error).value("reason").toString();
        return answer;
    }
    answer.failure = failure(done);
    if (answer.failure)
        return answer;
    // Exit 0 promises the mask and what it is; anything else is omalift
    // failing, never a lift of something else.
    const auto unreadable = [&](const char *why) {
        answer.failure = {Why::Unreadable, QString::fromLatin1(why)};
        return answer;
    };
    const QJsonObject json = report(done.error);
    if (!json.value("lifted").toBool())
        return unreadable("no JSON saying it lifted");
    const QImage png = QImage::fromData(done.output, "PNG");
    if (png.isNull())
        return unreadable("no mask on standard output");
    Cut cut;
    cut.bounds = box(json.value("subject"));
    if (cut.bounds.isEmpty() || !QRect(QPoint(0, 0), size).contains(cut.bounds) || cut.bounds.size() != png.size())
        return unreadable("a mask that isn't of this picture");
    cut.mask = png.convertToFormat(QImage::Format_Grayscale8);
    cut.outline = loops(json.value("outline"));
    answer.cut = cut;
    answer.outcome = Answer::Lifted;
    return answer;
}

}  // namespace omalift
