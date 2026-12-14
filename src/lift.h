#pragma once

#include <QImage>
#include <QMutex>
#include <QObject>
#include <QPointF>
#include <QPolygonF>
#include <QQuickImageProvider>
#include <QRectF>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>
#include <QVariantList>
#include <atomic>
#include <memory>
#include <vector>

#include "omalift.h"

class Backend;
class FilePicker;

// Lifting the subject out of the picture shown, with the optional omalift
// command (omalift.h). A press held still reads the picture
// (`omalift --save-reading`, into a file of this window's), so the long
// press that lifts, or L, mostly finds it read; once read, a lift from the
// reading (`--reading --at`) takes a moment. Once something has been lifted
// in the window, a picture left on screen a moment is read ahead, at idle
// priority, so the first press on it lifts as quickly as a second. One
// picture's reading is kept, and dropped, file and all, as soon as another
// picture shows. Points come
// and go as fractions of the upright picture, so the window's zoom, pan and
// turn are the window's business. What's lifted goes on the clipboard once,
// as it lands. plans/omaview.md has the design.
class Lift : public QObject {
    Q_OBJECT
    // `omalift --check` says lifting can work here. Without it there's no
    // lifting at all, no button, long press or key, and nothing is read:
    // Omaview is as it was before it could lift. Asked off the GUI thread
    // at start, and again when the window is brought back while it can't.
    Q_PROPERTY(bool available READ available NOTIFY availableChanged)
    // What's shown can be lifted from: a still picture from a file, with
    // omalift able to lift. Every way in (the button, L, the long press, the
    // help's rows) is offered only then.
    Q_PROPERTY(bool liftable READ liftable NOTIFY liftableChanged)
    Q_PROPERTY(bool lifted READ lifted NOTIFY stateChanged)
    // Something is lifted or being lifted: the window's clicks are the lift's.
    Q_PROPERTY(bool active READ active NOTIFY stateChanged)
    Q_PROPERTY(bool analysing READ analysing NOTIFY stateChanged)
    Q_PROPERTY(QPointF pressPoint READ pressPoint NOTIFY stateChanged)
    Q_PROPERTY(QRectF cutoutRect READ cutoutRect NOTIFY cutoutChanged)
    Q_PROPERTY(QUrl cutoutSource READ cutoutSource NOTIFY cutoutChanged)
    // The edge of what was pressed, which the light lights as it passes and
    // the subject rests with: a closed loop of evenly spaced points in the
    // upright picture's pixels (outlineSize), clockwise on screen, starting
    // from its point farthest from the press. Known, with the veil, as soon
    // as omalift answers (traced), ahead of the cutout.
    Q_PROPERTY(QSizeF outlineSize READ outlineSize NOTIFY traced)
    Q_PROPERTY(QVariantList outline READ outline NOTIFY traced)
    // The subject as omalift's mask has it, white, at most 1024 px across:
    // the light keeps to it.
    Q_PROPERTY(QUrl veilSource READ veilSource NOTIFY traced)
    // The save dialog is open for what's lifted.
    Q_PROPERTY(bool saving READ saving NOTIFY savingChanged)

public:
    enum class State { Idle, Analysing, Lifted };
    Q_ENUM(State)

    struct Options {
        QString cacheDirectory;  // for readings and Omasnap's files; empty is ~/.cache/omaview/lift
        QString omalift = QStringLiteral("omalift");  // the command; the tests' stand-in
        // How long a picture is left on screen before it's read ahead;
        // negative never. Long enough that flipping through a folder reads
        // nothing.
        int lookAheadMs = 2000;
        // Nothing is read ahead until something has been lifted in this
        // window (started()): someone who never lifts never pays for it.
        // True reads ahead from the first picture, for its tests.
        bool readAheadFromStart = false;
        // How long omalift may take to read a picture (two seconds or so on
        // a laptop), and to lift from a reading (half a second): past that
        // it has hung.
        int readTimeoutMs = 300000;
        int liftTimeoutMs = 30000;
        // Save's own dialog, apart from the window's; null is the portal's.
        FilePicker *picker = nullptr;
    };

    Lift(Backend *backend, const Options &options, QObject *parent = nullptr);
    explicit Lift(Backend *backend, QObject *parent = nullptr) : Lift(backend, Options{}, parent) {}
    ~Lift() override;

    bool available() const { return m_available; }
    bool liftable() const;
    // Something has been lifted in this window: pictures are read ahead.
    bool started() const { return m_started; }
    // Still asking omalift whether it can lift, for tests.
    bool checking() const { return m_checking; }
    State state() const { return m_state; }
    bool lifted() const { return m_state == State::Lifted; }
    bool active() const { return m_state != State::Idle; }
    bool analysing() const { return m_state == State::Analysing; }
    QPointF pressPoint() const { return m_pressAt; }
    QRectF cutoutRect() const { return m_cutoutRect; }
    QSize cutoutSize() const { return m_cutout.size(); }
    QUrl cutoutSource() const;
    QSizeF outlineSize() const { return QSizeF(m_pictureSize); }
    QVariantList outline() const;
    QUrl veilSource() const;
    bool saving() const { return m_saving; }
    // The reading's file once the picture is read, for tests.
    QString readingFile() const { return m_reading; }

    // The image provider the window shows the cutout through, owned by the
    // engine it's added to; it outlives this object safely.
    QQuickImageProvider *imageProvider();

    // A press held still at a point (fractions of the upright picture):
    // reads the picture, in case it lifts, or once read, lifts that point
    // ahead of the long press, quietly, keeping what comes back for it.
    Q_INVOKABLE void prepare(QPointF at);
    // That press was a click or a pan after all: whatever it started stops,
    // and nothing is said. A reading already done stays.
    Q_INVOKABLE void unprepare();
    // The long press, or L: lifts the subject at a point (fractions).
    Q_INVOKABLE void liftAt(QPointF at);
    // The button, or L with no pointer on the picture: lifts what the
    // picture is framed round, wherever it is in it, as omalift finds it
    // with no point. Off-centre subjects are found this way far more often
    // than from the middle (plans/omaview.md).
    Q_INVOKABLE void liftFramed();
    // Whether what's lifted covers a point of the picture (fractions).
    Q_INVOKABLE bool holds(QPointF at) const;
    // Puts it back, keeping the picture's reading for the next press.
    Q_INVOKABLE void drop();
    // Ctrl+C: on the clipboard again, in case something else was copied.
    Q_INVOKABLE void copy();
    // Saves what's lifted where the dialog says, turned as it shows.
    Q_INVOKABLE void save();
    // Opens what's lifted in Omasnap, as a PNG written under the cache and
    // kept a day, since Omasnap may read it after this window has closed;
    // puts it back once Omasnap has started: the work goes on there.
    Q_INVOKABLE void edit();

signals:
    void availableChanged();
    void liftableChanged();
    void stateChanged();
    void cutoutChanged();
    // The subject is known, its edge and veil ready, ahead of its cutout.
    void traced();
    void savingChanged();
    void notice(const QString &text);

private:
    struct Shown;  // the cutout as the window draws it, shared with the provider
    struct Result;

    void pictureChanged();
    void stopReading();
    void setState(State state);
    void checkAvailable();
    void setAvailable(bool available);
    void read(bool ahead = false);
    void lookAhead();
    void takeOverReading();
    void liftFrom(QPointF at);
    void onResult(const Result &result);
    void land(const Result &result);
    void setOutline(const QList<QPolygonF> &loops);
    void fail(const QString &why);
    void clear();
    void share(bool announce);
    static QString said(omalift::Why why);
    QString cacheDirectory() const;

    Backend *m_backend;
    Options m_options;
    std::unique_ptr<FilePicker> m_ownPicker;
    FilePicker *m_picker;
    bool m_saving = false;
    // A press's work, one job at a time and in order, so a lift waits for
    // the reading it needs.
    QThreadPool m_pool;
    // The PNG and the clipboard, apart from omalift's work.
    QThreadPool m_sharing;

    State m_state = State::Idle;
    bool m_available = false;
    bool m_checking = false;
    bool m_started = false;
    QTimer m_ahead;
    QUrl m_source;  // the picture the reading is of (its revision too)
    // Bumped when the picture changes or a reading stops: anything still
    // coming back for an older one is past.
    quint64 m_generation = 0;
    std::shared_ptr<std::atomic_bool> m_cancel = std::make_shared<std::atomic_bool>(false);
    // The lift asked for last; one superseded is stopped and comes to nothing.
    std::shared_ptr<std::atomic<quint64>> m_request = std::make_shared<std::atomic<quint64>>(0);
    bool m_readingNow = false;  // omalift is reading the picture
    bool m_readingAhead = false;  // ahead of any press, at idle priority
    // A press stopped a reading ahead to read at its own priority: should
    // it come to nothing, the picture is read ahead again.
    bool m_tookOver = false;
    // The readings' folder, made when the first is read and gone with the
    // window; the reading of the picture shown, once read.
    std::unique_ptr<QTemporaryDir> m_readings;
    QString m_reading;
    // Where a lift is wanted, from prepare or liftAt (none is (-1, -1));
    // whether it was asked for (liftAt), so only then is a failure said; and
    // what came back for it before it was.
    QPointF m_wantedAt = QPointF(-1, -1);
    bool m_asked = false;
    bool m_framed = false;  // the lift asked for has no point: liftFramed
    std::vector<Result> m_early;
    // The press of what's lifted, or being lifted.
    QPointF m_pressAt = QPointF(-1, -1);
    QImage m_cutout;
    // What Save was pressed on, kept until its dialog answers.
    struct Saving {
        QImage cutout;
        int rotation = 0;
        QString source;
    };
    Saving m_toSave;
    QRectF m_cutoutRect;
    QSize m_pictureSize;  // upright, as the outline is
    QPolygonF m_outline;
    QImage m_veil;
    std::shared_ptr<Shown> m_shown;
    quint64 m_serial = 0;
};
