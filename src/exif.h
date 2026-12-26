#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QString>
#include <optional>

// The EXIF tags someone asks about a photo: when and where it was taken,
// with what, and how. Qt reads only the orientation, so this reads the rest
// from the TIFF structure a camera writes into JPEG, PNG, WebP and TIFF files.
namespace exif {

enum class MeteringMode {
    Unknown,
    Average,
    CenterWeighted,
    Spot,
    MultiSpot,
    Pattern,
    Partial,
};

enum class WhiteBalance {
    Unknown,
    Auto,
    Manual,
};

enum class ColorSpace {
    Unknown,
    SRgb,
    AdobeRgb,
    Uncalibrated,
};

struct Tags {
    QDateTime taken;        // DateTimeOriginal, in the camera's own clock
    QString make;
    QString model;
    QString lens;
    double exposure = 0;    // seconds
    double aperture = 0;    // the f-number
    double focalLength = 0; // millimetres
    int focal35 = 0;        // the 35 mm equivalent
    int iso = 0;

    std::optional<bool> flashFired;
    std::optional<double> exposureBias;  // EV
    MeteringMode meteringMode = MeteringMode::Unknown;
    WhiteBalance whiteBalance = WhiteBalance::Unknown;
    ColorSpace colorSpace = ColorSpace::Unknown;
    QString artist;
    QString copyright;
    QString software;

    std::optional<double> latitude;   // signed decimal degrees, [-90, 90]
    std::optional<double> longitude;  // signed decimal degrees, [-180, 180]
    std::optional<double> altitude;   // signed metres above sea level

    bool empty() const;
    bool hasGps() const { return latitude.has_value() && longitude.has_value(); }
    // "Canon EOS R5", without the make twice when the model repeats it.
    QString camera() const;
    // OpenStreetMap link for the GPS location, or empty when none.
    QString mapUrl() const;
};

// Reads a file's tags; an empty Tags when it has none or isn't a format
// that carries them.
Tags read(const QString &path);
// The TIFF structure itself, from its "II" or "MM" header on.
Tags parse(const QByteArray &tiff);

QString mapUrl(double latitude, double longitude);
QString formatCoordinates(double latitude, double longitude);
QString formatAltitude(double meters);
QString formatExposureBias(double ev);
QString meteringModeName(MeteringMode mode);
QString whiteBalanceName(WhiteBalance mode);
QString colorSpaceName(ColorSpace space);

}  // namespace exif
