// Stands in for omalift (github.com/yamz8/omalift) in the window's tests, so
// they drive the real Lift, process and all, without the model. Files in
// $OMAVIEW_TEST_LIFT say how it behaves, and it logs what it was asked to
// do there:
//   check     its contents are why lifting can't work (--check fails);
//             "old" is an omalift from before --check
//   hold      while it exists, --save-reading waits (to be killed)
//   readfail  --save-reading fails
//   mode      how a lift answers: background (nothing there), fail, crash,
//             hang, garbage, wrongsize, longedge (an edge of 40000 points,
//             as a real one round a ragged subject can be); empty lifts
// A lift's mask is a disc about the point, a tenth of the picture's larger
// side across; with no point, about the picture's middle.

#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QImage>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QThread>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <unistd.h>

#ifdef Q_OS_LINUX
#include <sched.h>
#endif

namespace {

QString control;

QString read(const char *name) {
    QFile file(control + "/" + name);
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()).trimmed() : QString();
}

bool has(const char *name) {
    return QFile::exists(control + "/" + name);
}

void log(const QString &line) {
    QFile file(control + "/log");
    if (file.open(QIODevice::Append))
        file.write((line + "\n").toUtf8());
}

int fail(const QString &why) {
    fprintf(stderr, "%s\n", qPrintable(why));
    return 3;
}

QJsonObject box(QRect r) {
    return {{"x", r.x()}, {"y", r.y()}, {"width", r.width()}, {"height", r.height()}};
}

}  // namespace

int main(int argc, char *argv[]) {
    QCoreApplication app(argc, argv);
    control = qEnvironmentVariable("OMAVIEW_TEST_LIFT");
    const QStringList args = app.arguments().mid(1);
    if (args == QStringList{"--check"}) {
        const QString why = read("check");
        if (why == "old") {
            fprintf(stderr, "Unknown option 'check'.\nUsage: omalift [options] picture\n  --at X,Y\n");
            return 2;
        }
        return why.isEmpty() ? 0 : fail(why);
    }
    if (args.size() < 3)
        return 2;
    const QString path = args.at(0);
    if (args.at(1) == "--save-reading") {
        int policy = -1;
#ifdef Q_OS_LINUX
        policy = sched_getscheduler(0);
#endif
        const qint64 pid = getpid();
        log(QString("read %1 %2 %3").arg(pid).arg(policy).arg(QDateTime::currentMSecsSinceEpoch()));
        while (has("hold"))
            QThread::msleep(5);
        if (has("readfail"))
            return fail("The stand-in couldn't read it.");
        QFile reading(args.at(2));
        if (!reading.open(QIODevice::WriteOnly) || reading.write("OMALIFTR " + path.toUtf8()) < 0)
            return fail("Could not write the reading");
        log(QString("read-done %1").arg(pid));
        return 0;
    }
    if (args.at(1) != "--reading")
        return 2;
    QFile reading(args.at(2));
    if (!reading.open(QIODevice::ReadOnly) || reading.readAll() != "OMALIFTR " + path.toUtf8())
        return fail("That reading isn't of this picture.");
    QList<QPointF> in;
    for (qsizetype k = 3; k + 1 < args.size(); ++k)
        if (args.at(k) == "--at") {
            const QStringList xy = args.at(k + 1).split(',');
            in << QPointF(xy.value(0).toDouble(), xy.value(1).toDouble());
        }
    if (in.isEmpty())
        log("lift framed");
    else
        log(QString("lift %1 %2").arg(in.value(0).x()).arg(in.value(0).y()));

    const QString mode = read("mode");
    if (mode == "fail")
        return fail("The stand-in failed.");
    if (mode == "crash")
        raise(SIGKILL);
    if (mode == "hang")
        for (;;)
            QThread::msleep(100);
    if (mode == "garbage") {
        fwrite("not a picture", 1, 13, stdout);
        fprintf(stderr, "{\"lifted\": true, \"candidate\": 1, \"width\": 4, \"height\": 4}\n");
        return 0;
    }
    if (mode == "background") {
        fprintf(stderr, "{\"lifted\": false, \"reason\": \"Nothing stands out there.\"}\n");
        return 1;
    }

    QImageReader picture(path);
    picture.setAutoTransform(true);
    const QSize size = picture.size().isValid() ? picture.size() : picture.read().size();
    if (size.isEmpty())
        return fail("Could not read the picture.");
    if (in.isEmpty())
        in << QPointF(size.width() / 2.0, size.height() / 2.0);
    const double r = std::max(size.width(), size.height()) / 20.0;
    QImage mask(size, QImage::Format_Grayscale8);
    mask.fill(0);
    QPainter painter(&mask);
    painter.setPen(Qt::NoPen);
    painter.setBrush(Qt::white);
    painter.drawEllipse(in.first(), r, r);
    painter.end();
    const QRect bounds = QRectF(in.first() - QPointF(r, r), QSizeF(2 * r, 2 * r)).toAlignedRect() & mask.rect();
    QJsonArray loop;
    const int points = mode == "longedge" ? 40000 : 32;
    for (int a = 0; a < points; ++a)
        loop << in.first().x() + r * std::cos(a * 2 * M_PI / points)
             << in.first().y() + r * std::sin(a * 2 * M_PI / points);
    QJsonArray outline;
    outline.append(loop);  // a list of loops: not QJsonArray{loop}, which copies
    QJsonObject json{{"lifted", true}, {"subject", box(bounds)}, {"outline", outline}};
    QImage png = mask.copy(bounds);
    if (mode == "wrongsize")
        png = png.scaled(png.size() / 2);
    json["width"] = png.width();
    json["height"] = png.height();
    QFile output;
    if (!output.open(stdout, QIODevice::WriteOnly) || !png.save(&output, "PNG"))
        return fail("Could not write the mask.");
    output.close();
    fprintf(stderr, "%s\n", QJsonDocument(json).toJson(QJsonDocument::Compact).constData());
    return 0;
}
