#include "lift.h"

#include <QBuffer>
#include <QClipboard>
#include <QDateTime>
#include <QDir>
#include <QEventLoopLocker>
#include <QSaveFile>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QGuiApplication>
#include <QLineF>
#include <QLoggingCategory>
#include <QPointer>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTransform>
#include <QtConcurrent>
#include <cmath>
#include <limits>
#include <memory>

#include "backend.h"
#include "frames.h"
#include "picture.h"
#include "portalfilepicker.h"

#ifdef Q_OS_LINUX
#include <cerrno>
#include <csignal>
#endif

// When a lift's stages happen and how long they take, for measuring it:
// QT_LOGGING_RULES=omaview.lift.debug=true (README's Development has more).
Q_LOGGING_CATEGORY(liftLog, "omaview.lift", QtWarningMsg)

namespace {

bool inside(QPointF at) { return at.x() >= 0 && at.y() >= 0 && at.x() < 1 && at.y() < 1; }

QByteArray png(const QImage &image) {
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG", frames::cutoutPngQuality);
    return bytes;
}

// The cutout as it shows, turned as the picture is: off the GUI thread, as
// it's a whole photo's worth of pixels at most.
QImage turned(const QImage &cutout, int rotation) {
    return rotation % 360 ? cutout.transformed(QTransform().rotate(rotation)) : cutout;
}

// A process of this user's still running; another PID namespace sharing
// this cache would look gone, and lose its reading (its next lift reads the
// picture again).
bool alive(qint64 pid) {
#ifdef Q_OS_LINUX
    // A name no process could have is left alone rather than signalled.
    if (pid <= 0 || qint64(pid_t(pid)) != pid)
        return true;
    return pid == QCoreApplication::applicationPid() || ::kill(pid_t(pid), 0) == 0 || errno == EPERM;
#else
    Q_UNUSED(pid);
    return true;
#endif
}

// The readings' folders of windows that went without removing them (killed):
// only real folders named as this makes them, `pid-XXXXXX`, never a link.
void sweep(const QString &cache) {
    static const QRegularExpression name(QStringLiteral("^(\\d+)-[A-Za-z0-9]{6}$"));
    for (const QFileInfo &entry : QDir(cache).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks)) {
        const QRegularExpressionMatch match = name.match(entry.fileName());
        if (match.hasMatch() && !alive(match.captured(1).toLongLong()))
            QDir(entry.filePath()).removeRecursively();
    }
}

// The subject in white, the picture at most 1024 pixels across, as
// omalift's mask has it: the light keeps to it.
QImage veilOf(const omalift::Cut &cut, QSize picture) {
    if (cut.mask.isNull() || picture.isEmpty())
        return {};
    const double scale = std::min(1.0, 1024.0 / std::max(picture.width(), picture.height()));
    const QSize size(std::max(1, qRound(picture.width() * scale)), std::max(1, qRound(picture.height() * scale)));
    const QRect at = QRectF(cut.bounds.x() * scale, cut.bounds.y() * scale, cut.bounds.width() * scale,
                            cut.bounds.height() * scale)
                         .toAlignedRect()
                         .intersected(QRect(QPoint(0, 0), size));
    QImage veil(size, QImage::Format_ARGB32_Premultiplied);
    veil.fill(Qt::transparent);
    if (at.isEmpty())
        return veil;
    const QImage small = cut.mask.scaled(at.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    for (int y = 0; y < small.height(); ++y) {
        const uchar *in = small.constScanLine(y);
        QRgb *line = reinterpret_cast<QRgb *>(veil.scanLine(at.top() + y)) + at.left();
        for (int x = 0; x < small.width(); ++x)
            line[x] = qRgba(in[x], in[x], in[x], in[x]);
    }
    return veil;
}

// The loop with each point the Gaussian-weighted mean of its neighbours,
// `sigma` points either way, wrapping round.
QPolygonF smoothLoop(const QPolygonF &points, double sigma) {
    const int n = int(points.size());
    const int reach = int(std::ceil(3 * sigma));
    std::vector<double> weights(2 * reach + 1);
    double total = 0;
    for (int j = -reach; j <= reach; ++j)
        total += weights[j + reach] = std::exp(-j * j / (2 * sigma * sigma));
    QPolygonF smooth(n);
    for (int i = 0; i < n; ++i) {
        QPointF sum;
        for (int j = -reach; j <= reach; ++j)
            sum += points[((i + j) % n + n) % n] * weights[j + reach];
        smooth[i] = sum / total;
    }
    return smooth;
}

// The cutout's PNG for Omasnap, in a folder of its own under the cache's
// `kept`, so it keeps its name; ones over a day old go as it's written.
QString keep(const QString &cache, const QString &name, const QByteArray &png) {
    static std::atomic<quint64> count{0};
    const QDir kept(cache + "/kept");
    const QDateTime now = QDateTime::currentDateTime();
    if (!QFileInfo(kept.path()).isSymLink())
        for (const QFileInfo &folder : kept.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks))
            if (folder.lastModified().secsTo(now) > 24 * 3600)
                QDir(folder.filePath()).removeRecursively();
    const QString folder =
        kept.filePath(QString::number(now.toMSecsSinceEpoch()) + "-" + QString::number(++count));
    if (!QDir().mkpath(folder))
        return {};
    QSaveFile file(folder + "/" + name);
    if (!file.open(QIODevice::WriteOnly) || file.write(png) != png.size() || !file.commit())
        return {};
    return file.fileName();
}

// The picture through the cut's mask, cropped to it: straight alpha, so the
// colours at a soft edge survive into a PNG. A picture that was see-through
// already stays so.
QImage cutoutOf(const QImage &picture, const omalift::Cut &cut) {
    if (picture.isNull() || cut.bounds.isEmpty() || !picture.rect().contains(cut.bounds))
        return {};
    QImage out = picture.copy(cut.bounds).convertToFormat(QImage::Format_ARGB32);
    for (int y = 0; y < out.height(); ++y) {
        QRgb *line = reinterpret_cast<QRgb *>(out.scanLine(y));
        const uchar *mask = cut.mask.constScanLine(y);
        for (int x = 0; x < out.width(); ++x)
            line[x] = qRgba(qRed(line[x]), qGreen(line[x]), qBlue(line[x]), (qAlpha(line[x]) * mask[x] + 127) / 255);
    }
    return out;
}

}  // namespace

struct Lift::Shown {
    QMutex lock;
    QImage image;
    QImage veil;
};

struct Lift::Result {
    // Traced comes as soon as omalift answers, Lifted once it's cut out.
    enum Kind { Read, Traced, Lifted };
    Kind kind = Read;
    quint64 generation = 0;
    quint64 request = 0;
    omalift::Failure failure;
    bool nothing = false;     // omalift's exit 1: nothing there it's sure of
    bool unreadable = false;  // omalift lifted, but the picture couldn't be read here
    bool noFolder = false;    // the reading had nowhere to go
    QString reading;
    QImage cutout;
    QRect bounds;
    QList<QPolygonF> outline;
    QImage veil;
};

namespace {

// Serves the cutout to the window's Image, on Qt Quick's loader thread.
class CutoutProvider : public QQuickImageProvider {
public:
    explicit CutoutProvider(std::function<QImage(const QString &)> current)
        : QQuickImageProvider(Image), m_current(std::move(current)) {}
    QImage requestImage(const QString &id, QSize *size, const QSize &requestedSize) override {
        QImage image = m_current(id);
        if (size)
            *size = image.size();
        if (requestedSize.isValid() && !image.isNull())
            image = image.scaled(requestedSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        return image;
    }

private:
    std::function<QImage(const QString &)> m_current;
};

}  // namespace

Lift::Lift(Backend *backend, const Options &options, QObject *parent)
    : QObject(parent), m_backend(backend), m_options(options), m_picker(options.picker),
      m_shown(std::make_shared<Shown>()) {
    if (!m_picker) {
        m_ownPicker = std::make_unique<PortalFilePicker>();
        m_picker = m_ownPicker.get();
    }
    connect(m_picker, &FilePicker::saveSelected, this, [this](const QUrl &url) {
        if (!std::exchange(m_saving, false))
            return;
        emit savingChanged();
        // What Save was pressed on: the dialog is no part of the window,
        // and the cutout may have been put back while it was open.
        const Saving saving = std::exchange(m_toSave, {});
        const QString path = url.toLocalFile();
        if (saving.cutout.isNull() || path.isEmpty())
            return;
        if (QFileInfo(path) == QFileInfo(saving.source)) {
            emit notice(tr("Won't save over the picture itself."));
            return;
        }
        const QImage cutout = saving.cutout;
        const int rotation = saving.rotation;
        QPointer<Lift> self(this);
        (void)QtConcurrent::run([self, cutout, rotation, path] {
            QEventLoopLocker keepRunning;
            QString error;
            const bool saved = frames::savePng(turned(cutout, rotation), path, &error, frames::cutoutPngQuality);
            QMetaObject::invokeMethod(qApp, [self, saved, path, error] {
                if (self)
                    emit self->notice(saved ? tr("Saved %1").arg(QFileInfo(path).fileName())
                                            : tr("Could not save the cutout: %1").arg(error));
            }, Qt::QueuedConnection);
        });
    });
    const auto closed = [this] {
        m_toSave = {};
        if (!std::exchange(m_saving, false))
            return false;
        emit savingChanged();
        return true;
    };
    connect(m_picker, &FilePicker::cancelled, this, closed);
    // The dialog could not be shown: said, as the window says it of its own.
    connect(m_picker, &FilePicker::failed, this, [this, closed](const QString &message) {
        if (closed())
            emit notice(message);
    });
    m_pool.setMaxThreadCount(1);
    m_sharing.setMaxThreadCount(1);
    m_started = options.readAheadFromStart;
    m_ahead.setSingleShot(true);
    // A coarse timer may fire up to 5% early; the delay is a promise not to
    // read a picture sooner.
    m_ahead.setTimerType(Qt::PreciseTimer);
    m_ahead.setInterval(std::max(0, options.lookAheadMs));
    connect(&m_ahead, &QTimer::timeout, this, &Lift::lookAhead);
    checkAvailable();
    // Installed while the window was elsewhere: asked again when it's
    // brought back (omalift --check, off the GUI thread). Once it can lift,
    // a lift that finds it can't any more asks again (fail).
    if (auto *gui = qobject_cast<QGuiApplication *>(QCoreApplication::instance()))
        connect(gui, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
            if (state == Qt::ApplicationActive && !m_available)
                checkAvailable();
        });
    m_source = m_backend->pictureSource();
    connect(m_backend, &Backend::mediaChanged, this, &Lift::pictureChanged);
    connect(m_backend, &Backend::pictureChanged, this, &Lift::pictureChanged);
    connect(m_backend, &Backend::errorChanged, this, &Lift::liftableChanged);
}

Lift::~Lift() {
    // Kills any omalift still running, and waits for it: the readings'
    // folder goes after, with nothing still writing to it.
    *m_cancel = true;
    ++*m_request;
    m_pool.waitForDone();
    m_sharing.waitForDone();
}

QQuickImageProvider *Lift::imageProvider() {
    const std::shared_ptr<Shown> shown = m_shown;
    return new CutoutProvider([shown](const QString &id) {
        QMutexLocker locker(&shown->lock);
        return id.startsWith(QLatin1String("veil/")) ? shown->veil : shown->image;
    });
}

QVariantList Lift::outline() const {
    QVariantList list;
    for (const QPointF &point : m_outline)
        list << point;
    return list;
}

QUrl Lift::veilSource() const {
    return m_veil.isNull() ? QUrl() : QUrl(QStringLiteral("image://lift/veil/%1").arg(m_serial));
}

QUrl Lift::cutoutSource() const {
    return m_cutout.isNull() ? QUrl() : QUrl(QStringLiteral("image://lift/%1").arg(m_serial));
}

QString Lift::cacheDirectory() const {
    if (!m_options.cacheDirectory.isEmpty())
        return m_options.cacheDirectory;
    return QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + "/omaview/lift";
}

void Lift::checkAvailable() {
    if (std::exchange(m_checking, true))
        return;
    QPointer<Lift> self(this);
    const QString program = m_options.omalift;
    (void)QtConcurrent::run([self, program] {
        const QString why = omalift::unavailable(program);
        if (!why.isEmpty())
            qCDebug(liftLog, "can't lift: omalift %s", qPrintable(why));
        QMetaObject::invokeMethod(qApp, [self, why] {
            if (!self)
                return;
            self->m_checking = false;
            self->setAvailable(why.isEmpty());
        }, Qt::QueuedConnection);
    });
}

void Lift::setAvailable(bool available) {
    if (available == m_available)
        return;
    m_available = available;
    if (!available) {
        // Taken away: whatever was lifted or being read goes with it.
        stopReading();
        if (!m_reading.isEmpty())
            QFile::remove(std::exchange(m_reading, QString()));
        drop();
    } else if (m_started && liftable() && m_options.lookAheadMs >= 0 && m_reading.isEmpty()) {
        m_ahead.start();
    }
    emit availableChanged();
    emit liftableChanged();
}

// A still picture from a file: a moving one (a GIF, an animated WebP) has
// no one frame to lift from, and a press on it does what it always did.
bool Lift::liftable() const {
    return m_available && m_backend->isPicture() && !m_backend->filePath().isEmpty() && !m_backend->animated()
        && m_backend->error().isEmpty();
}

void Lift::setState(State state) {
    if (state == m_state)
        return;
    m_state = state;
    emit stateChanged();
}

// Another picture: what was read of the last one, and anything still
// reading it, goes.
void Lift::pictureChanged() {
    emit liftableChanged();
    const QUrl source = m_backend->isPicture() ? m_backend->pictureSource() : QUrl();
    if (source == m_source && !source.isEmpty())
        return;
    m_source = source;
    stopReading();
    m_tookOver = false;
    if (!m_reading.isEmpty())
        QFile::remove(std::exchange(m_reading, QString()));
    drop();
    // Read once it has been on screen a moment; stepping on before then
    // starts nothing.
    m_ahead.stop();
    if (m_started && liftable() && m_options.lookAheadMs >= 0)
        m_ahead.start();
}

void Lift::lookAhead() {
    if (m_started && liftable() && m_reading.isEmpty() && !m_readingNow)
        read(true);
}

// A press while the picture is read ahead: that omalift is idle for good
// and would crawl under any load, so it's stopped, and the press reads the
// picture again at normal priority, from the start.
void Lift::takeOverReading() {
    m_ahead.stop();
    if (!m_readingAhead)
        return;
    stopReading();
    m_tookOver = true;
}

// Whatever omalift is doing is killed; a reading it was writing is never
// finished, so never left behind.
void Lift::stopReading() {
    *m_cancel = true;
    m_cancel = std::make_shared<std::atomic_bool>(false);
    ++m_generation;
    m_readingNow = false;
    m_readingAhead = false;
}

void Lift::prepare(QPointF at) {
    // While a lift is under way, a press waits for it.
    if (!liftable() || !inside(at) || m_state == State::Analysing)
        return;
    m_wantedAt = at;
    m_asked = false;
    m_framed = false;
    m_early.clear();
    takeOverReading();
    if (!m_reading.isEmpty())
        liftFrom(at);
    else if (!m_readingNow)
        read();
}

void Lift::unprepare() {
    if (m_asked || m_wantedAt.x() < 0)
        return;
    // Not a lift after all: nothing it started goes on, and nothing stays
    // but a reading already done.
    m_wantedAt = QPointF(-1, -1);
    m_early.clear();
    ++*m_request;
    if (m_readingNow) {
        stopReading();
        // Still on screen: read ahead as it would have been, at once if it
        // was being read ahead when the press came.
        if (std::exchange(m_tookOver, false))
            read(true);
        else if (m_started && m_options.lookAheadMs >= 0)
            m_ahead.start();
    }
}

void Lift::liftAt(QPointF at) {
    // Nothing to say on a moving picture, or without omalift: nothing on
    // screen offered a lift there.
    if (!liftable() || !inside(at))
        return;
    qCDebug(liftLog, "lift asked");
    // What was lifted goes; the press held here may have lifted ahead.
    const bool same = m_wantedAt.x() >= 0 && QLineF(m_wantedAt, at).length() < 0.002;
    std::vector<Result> early = same ? std::exchange(m_early, {}) : std::vector<Result>();
    clear();
    takeOverReading();
    m_pressAt = at;
    m_wantedAt = at;
    m_asked = true;
    m_framed = false;
    // Always said, as the press point may have moved with the state the same.
    m_state = State::Analysing;
    emit stateChanged();
    if (!early.empty()) {
        for (const Result &result : early)
            onResult(result);
    } else if (!m_reading.isEmpty()) {
        // Unless it's under way for this point already.
        if (!same)
            liftFrom(at);
    } else if (!m_readingNow) {
        read();
    }
}

void Lift::liftFramed() {
    if (!liftable())
        return;
    qCDebug(liftLog, "lift asked, of what the picture is framed round");
    clear();
    takeOverReading();
    m_early.clear();
    // The light gathers in the middle until the subject is known, then
    // starts from its middle.
    m_pressAt = QPointF(0.5, 0.5);
    m_wantedAt = m_pressAt;
    m_asked = true;
    m_framed = true;
    m_state = State::Analysing;
    emit stateChanged();
    if (!m_reading.isEmpty())
        liftFrom(m_wantedAt);
    else if (!m_readingNow)
        read();
}

bool Lift::holds(QPointF at) const {
    if (m_cutout.isNull() || m_cutoutRect.isEmpty())
        return false;
    const QPointF in((at.x() - m_cutoutRect.x()) / m_cutoutRect.width() * m_cutout.width(),
                     (at.y() - m_cutoutRect.y()) / m_cutoutRect.height() * m_cutout.height());
    const QPoint pixel(int(std::floor(in.x())), int(std::floor(in.y())));
    return m_cutout.rect().contains(pixel) && qAlpha(m_cutout.pixel(pixel)) > 0;
}

// What's lifted, gone from the window.
void Lift::clear() {
    m_pressAt = QPointF(-1, -1);
    if (m_cutout.isNull() && m_veil.isNull())
        return;
    m_cutout = QImage();
    m_cutoutRect = QRectF();
    m_outline.clear();
    m_veil = QImage();
    // An edit of what was lifted, still writing it for Omasnap, mustn't put
    // back a lift asked for since.
    ++m_serial;
    {
        QMutexLocker locker(&m_shown->lock);
        m_shown->image = QImage();
        m_shown->veil = QImage();
    }
    emit cutoutChanged();
    emit traced();
}

void Lift::drop() {
    // A lift under way stops; a reading under way goes on, for the next press.
    ++*m_request;
    m_wantedAt = QPointF(-1, -1);
    m_asked = false;
    m_framed = false;
    m_early.clear();
    clear();
    setState(State::Idle);
}

void Lift::read(bool ahead) {
    m_readingNow = true;
    m_readingAhead = ahead;
    // Made on the first read, and again on the next if it couldn't be: the
    // cache may be writable by then.
    const bool first = !m_readings || !m_readings->isValid();
    if (first) {
        QDir().mkpath(cacheDirectory());
        m_readings = std::make_unique<QTemporaryDir>(
            QDir(cacheDirectory()).filePath(QStringLiteral("%1-XXXXXX").arg(QCoreApplication::applicationPid())));
    }
    const QString reading =
        m_readings->isValid() ? m_readings->filePath(QStringLiteral("%1.reading").arg(m_generation)) : QString();
    const quint64 generation = m_generation;
    const auto cancelled = m_cancel;
    const QString path = m_backend->filePath();
    const QString program = m_options.omalift, cache = cacheDirectory();
    const int timeout = m_options.readTimeoutMs;
    QPointer<Lift> self(this);
    qCDebug(liftLog, ahead ? "reading ahead" : "reading");
    (void)QtConcurrent::run(&m_pool, [=] {
        if (first)
            sweep(cache);
        QElapsedTimer clock;
        clock.start();
        Result result;
        result.generation = generation;
        if (reading.isEmpty()) {
            result.failure = {omalift::Why::NotStarted, QStringLiteral("no folder for the reading under ") + cache};
            result.noFolder = true;
        } else {
            const omalift::Run run = omalift::run(program, {path, QStringLiteral("--save-reading"), reading},
                                                  [&] { return cancelled->load(); }, timeout, ahead);
            result.failure = omalift::failure(run);
            if (!result.failure && !QFileInfo(reading).isFile())
                result.failure = {omalift::Why::Unreadable, QStringLiteral("it said it read the picture, but wrote nothing")};
            if (result.failure || run.cancelled)
                QFile::remove(reading);
            else
                result.reading = reading;
        }
        if (!result.reading.isEmpty())
            qCDebug(liftLog, "read in %lld ms", clock.elapsed());
        QMetaObject::invokeMethod(qApp, [self, result] {
            if (self)
                self->onResult(result);
            else if (!result.reading.isEmpty())
                QFile::remove(result.reading);
        }, Qt::QueuedConnection);
    });
}

// Lifts at a point from the reading: omalift answers with the mask, and the
// cutout is cut here from the picture, decoded only once omalift has found
// something and let go of it again.
void Lift::liftFrom(QPointF at) {
    const quint64 request = ++*m_request;
    const quint64 generation = m_generation;
    const auto latest = m_request;
    const auto cancelled = m_cancel;
    const QString path = m_backend->filePath(), reading = m_reading, program = m_options.omalift;
    const QSize size = m_backend->pictureSize();
    const std::optional<QPointF> point =
        m_framed ? std::nullopt : std::optional<QPointF>(QPointF(at.x() * size.width(), at.y() * size.height()));
    const int timeout = m_options.liftTimeoutMs;
    QPointer<Lift> self(this);
    (void)QtConcurrent::run(&m_pool, [=] {
        const auto stopped = [&] { return cancelled->load() || *latest != request; };
        if (stopped())
            return;
        QElapsedTimer clock;
        clock.start();
        const omalift::Answer answer = omalift::lift(program, path, reading, size, point, stopped, timeout);
        qCDebug(liftLog, "omalift answered in %lld ms", clock.elapsed());
        if (answer.outcome == omalift::Answer::Cancelled)
            return;
        const auto send = [self](const Result &result) {
            QMetaObject::invokeMethod(qApp, [self, result] {
                if (self)
                    self->onResult(result);
            }, Qt::QueuedConnection);
        };
        if (answer.outcome == omalift::Answer::Lifted) {
            // What shows at once: the edge and the veil, ahead of the cutout.
            Result traced;
            traced.kind = Result::Traced;
            traced.generation = generation;
            traced.request = request;
            traced.outline = answer.cut.outline;
            traced.bounds = answer.cut.bounds;
            traced.veil = veilOf(answer.cut, size);
            send(traced);
        }
        Result result;
        result.kind = Result::Lifted;
        result.generation = generation;
        result.request = request;
        result.failure = answer.failure;
        result.nothing = answer.outcome == omalift::Answer::Nothing;
        if (answer.outcome == omalift::Answer::Lifted) {
            const QImage picture = picture::load(path);
            if (stopped())
                return;
            result.bounds = answer.cut.bounds;
            result.cutout = cutoutOf(picture, answer.cut);
            result.unreadable = result.cutout.isNull();
            qCDebug(liftLog, "cut out in %lld ms", clock.elapsed());
        }
        send(result);
    });
}

void Lift::onResult(const Result &result) {
    if (result.generation != m_generation) {
        // Of a picture since gone, or a reading since stopped.
        if (!result.reading.isEmpty())
            QFile::remove(result.reading);
        return;
    }
    if (result.kind == Result::Read) {
        m_readingNow = false;
        m_readingAhead = false;
        m_tookOver = false;
        if (result.failure) {
            // Said only for a lift that was asked for; a press that let go
            // before then wanted nothing.
            if (result.noFolder)
                qWarning("omaview: %s", qPrintable(result.failure.detail));
            else
                qWarning("omaview: omalift couldn't read the picture: %s", qPrintable(result.failure.detail));
            if (m_asked)
                fail(result.noFolder ? tr("could not write to %1").arg(QDir::toNativeSeparators(cacheDirectory()))
                                     : said(result.failure.why));
            m_wantedAt = QPointF(-1, -1);
            return;
        }
        m_reading = result.reading;
        if (m_wantedAt.x() >= 0)
            liftFrom(m_wantedAt);
        return;
    }
    if (result.request != *m_request)
        return;
    if (!m_asked) {
        // Ahead of the long press: kept for it.
        m_early.push_back(result);
        return;
    }
    if (result.kind == Result::Traced) {
        m_pictureSize = m_backend->pictureSize();
        if (m_framed && !result.bounds.isEmpty() && !m_pictureSize.isEmpty()) {
            // No press: the light starts from the subject's middle.
            const QPointF middle = QRectF(result.bounds).center();
            m_pressAt = QPointF(middle.x() / m_pictureSize.width(), middle.y() / m_pictureSize.height());
            emit stateChanged();
        }
        setOutline(result.outline);
        m_veil = result.veil;
        ++m_serial;
        {
            QMutexLocker locker(&m_shown->lock);
            m_shown->veil = m_veil;
        }
        emit traced();
        return;
    }
    if (result.failure) {
        qWarning("omaview: omalift couldn't lift: %s", qPrintable(result.failure.detail));
        fail(said(result.failure.why));
        return;
    }
    if (result.nothing) {
        // On background, on what the model isn't sure of, or on a word.
        qCDebug(liftLog, "nothing to lift: %s", qPrintable(result.failure.detail));
        drop();
        emit notice(tr("Nothing to lift there."));
        return;
    }
    if (result.unreadable) {
        fail(tr("this picture could not be read"));
        return;
    }
    land(result);
}

QString Lift::said(omalift::Why why) {
    switch (why) {
    case omalift::Why::NotStarted:
        return tr("omalift could not be started");
    case omalift::Why::Crashed:
        return tr("omalift crashed");
    case omalift::Why::TimedOut:
        return tr("omalift took too long");
    case omalift::Why::Refused:
        return tr("omalift reported an error");
    case omalift::Why::Unreadable:
    case omalift::Why::None:
        break;
    }
    return tr("omalift gave an answer that could not be read");
}

void Lift::fail(const QString &why) {
    drop();
    emit notice(tr("Could not lift the subject: %1").arg(why));
    // Its model may have gone since it was asked: asked again.
    checkAvailable();
}

void Lift::land(const Result &result) {
    m_wantedAt = QPointF(-1, -1);
    m_cutout = result.cutout;
    const QSizeF size = m_backend->pictureSize();
    m_cutoutRect = QRectF(result.bounds.x() / size.width(), result.bounds.y() / size.height(),
                          result.bounds.width() / size.width(), result.bounds.height() / size.height());
    ++m_serial;
    {
        QMutexLocker locker(&m_shown->lock);
        m_shown->image = m_cutout;
    }
    qCDebug(liftLog, "lifted");
    // From now on, pictures are read ahead.
    m_started = true;
    emit cutoutChanged();
    setState(State::Lifted);
    // Copied without a word, once: the lift is the sign it worked.
    share(false);
}

// The loop around the press, the outer edge nearest it, as evenly spaced
// points from the one farthest from the press.
void Lift::setOutline(const QList<QPolygonF> &loops) {
    m_outline.clear();
    const QPointF press(m_pressAt.x() * m_pictureSize.width(), m_pressAt.y() * m_pictureSize.height());
    const QPolygonF *nearest = nullptr;
    double best = std::numeric_limits<double>::max();
    for (const QPolygonF &loop : loops) {
        // Holes run the other way round, and are never it.
        double area = 0;
        for (int k = 0; k < loop.size(); ++k)
            area += loop[k].x() * loop[(k + 1) % loop.size()].y() - loop[(k + 1) % loop.size()].x() * loop[k].y();
        if (area <= 0)
            continue;
        for (const QPointF &point : loop) {
            const double distance = QLineF(point, press).length();
            if (distance < best) {
                best = distance;
                nearest = &loop;
            }
        }
    }
    if (!nearest || nearest->size() < 3)
        return;
    const QPolygonF &loop = *nearest;
    int far = 0;
    for (int k = 1; k < loop.size(); ++k)
        if (QLineF(loop[k], press).length() > QLineF(loop[far], press).length())
            far = k;
    std::vector<double> along(loop.size() + 1, 0);
    for (int k = 0; k < loop.size(); ++k)
        along[k + 1] = along[k] + QLineF(loop[(far + k) % loop.size()], loop[(far + k + 1) % loop.size()]).length();
    const double length = along.back();
    if (length <= 0)
        return;
    // Enough that a whole-picture subject's edge, at 4K, has a point every
    // ten pixels or so; smoothed only enough to take the mask's stairs out,
    // so it keeps to the cutout's own edge.
    QPolygonF points;
    int k = 0;
    for (int i = 0; i < 640; ++i) {
        const double at = length * i / 640;
        while (k + 1 < int(loop.size()) && along[k + 1] < at)
            ++k;
        const QPointF a = loop[(far + k) % loop.size()], b = loop[(far + k + 1) % loop.size()];
        const double span = along[k + 1] - along[k];
        points << (span > 0 ? a + (b - a) * ((at - along[k]) / span) : a);
    }
    m_outline = smoothLoop(points, 1);
}

// The cutout, turned as it shows, onto the clipboard, off the GUI thread.
// Silent unless Ctrl+C asked, or wl-copy didn't take it.
void Lift::share(bool announce) {
    const QImage cutout = m_cutout;
    const int rotation = m_backend->rotation();
    QPointer<Lift> self(this);
    (void)QtConcurrent::run(&m_sharing, [self, cutout, rotation, announce] {
        const QImage image = turned(cutout, rotation);
        const bool copied = frames::copyWithWlCopy(png(image));
        QMetaObject::invokeMethod(qApp, [self, image, copied, announce] {
            // Without wl-copy, Qt's clipboard holds it while the app runs.
            if (!copied)
                QGuiApplication::clipboard()->setImage(image);
            if (!self)
                return;
            if (announce)
                emit self->notice(tr("Copied the cutout"));
            // On Wayland, a copy that outlives the app is wl-copy's: a
            // silent copy that didn't take would paste something stale.
            else if (!copied && QGuiApplication::platformName() == QLatin1String("wayland"))
                emit self->notice(tr("Could not copy the cutout with wl-copy"));
        }, Qt::QueuedConnection);
    });
}

void Lift::copy() {
    if (m_state == State::Lifted)
        share(true);
}

void Lift::save() {
    if (m_state != State::Lifted)
        return;
    QString folder = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    if (!QDir(folder).exists())
        folder = QDir::homePath();
    m_toSave = {m_cutout, m_backend->rotation(), m_backend->filePath()};
    if (!std::exchange(m_saving, true))
        emit savingChanged();
    const QString base = QFileInfo(m_backend->filePath()).completeBaseName();
    m_picker->saveImage(QUrl::fromLocalFile(folder + "/" + base + "-cutout.png"), tr("Save Subject"));
}

void Lift::edit() {
    if (m_state != State::Lifted)
        return;
    const QImage cutout = m_cutout;
    const int rotation = m_backend->rotation();
    const QString cache = cacheDirectory();
    const QString name = QFileInfo(m_backend->filePath()).completeBaseName() + "-cutout.png";
    const quint64 serial = m_serial;
    QPointer<Lift> self(this);
    // The window closed meanwhile, Omasnap still opens: held from here, as
    // the cutout may wait behind a copy to the clipboard.
    auto keepRunning = std::make_shared<QEventLoopLocker>();
    (void)QtConcurrent::run(&m_sharing, [self, cutout, rotation, cache, name, serial, keepRunning] {
        const QString path = keep(cache, name, png(turned(cutout, rotation)));
        QMetaObject::invokeMethod(qApp, [self, path, serial, keepRunning] {
            if (!self)
                return;
            if (path.isEmpty())
                emit self->notice(tr("Could not write the cutout for Omasnap"));
            else if (self->m_backend->openIn(QStringLiteral("Omasnap"), path) && serial == self->m_serial)
                self->drop();
        }, Qt::QueuedConnection);
    });
}
