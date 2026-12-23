// SPDX-License-Identifier: GPL-3.0-or-later
// What the live studio shows and plays: scenes made of sources, sound inputs,
// and where the result goes.
#pragma once
#include "core/Model.h"
#include <QColor>
#include <QTransform>

namespace omc {

enum class SourceKind { Screen, Window, Camera, Image, Movie, Text, Colour, Project };

struct LiveSource {
    QString id, name;
    SourceKind kind = SourceKind::Colour;
    QString target;                 // screen, window or camera name; file; text
    double x = 0, y = 0;            // centre, fractions of the picture from its middle
    double scale = 1, rotation = 0, opacity = 1; // 1 = fits in the picture
    double cropLeft = 0, cropTop = 0, cropRight = 0, cropBottom = 0; // fractions
    bool visible = true, locked = false, mirror = false;
    bool cursor = true;             // screen and window
    QString mode;                   // camera: "1920x1080@60", empty = best
    QColor colour{0x7c, 0x4d, 0xff};
    double textSize = 0.1;
    Key key;
    Grade grade;
    double gain = 0; bool muted = false; // sound of a movie or a project
    bool operator==(const LiveSource &) const = default;
};

struct Scene { QString id, name; std::vector<LiveSource> sources; bool operator==(const Scene &) const = default; }; // bottom to top

struct LiveAudio {
    QString id, name, device;       // device: empty = the default one
    bool desktop = false;           // what the computer plays, instead of a microphone
    double gain = 0; bool muted = false;
    int delay = 0;                  // ms, to match a late camera
    Sound sound;
    bool operator==(const LiveAudio &) const = default;
};

struct Destination { QString service, url; bool on = false; bool operator==(const Destination &) const = default; }; // keys are kept apart, see KeyStore

struct LiveSetup {
    int width = 1920, height = 1080, fps = 60;
    std::vector<Scene> scenes;
    QString transition = "dissolve"; int transitionMs = 400;
    std::vector<LiveAudio> audio;
    std::vector<Destination> destinations;
    QString encoder = "libx264";
    int videoKbps = 6000, audioKbps = 160;
    QString folder, container = "mkv";
    bool losslessSound = false;     // of the recording
    bool operator==(const LiveSetup &) const = default;

    static LiveSetup createDefault();
    const Scene *scene(const QString &id) const;
    Scene *scene(const QString &id) { return const_cast<Scene *>(std::as_const(*this).scene(id)); }
    LiveSource *source(const QString &scene, const QString &id);
    QJsonObject toJson() const;
    static LiveSetup fromJson(const QJsonObject &);
    static QString file();          // where the studio keeps it
    static LiveSetup load();
    bool save() const;
};
using LiveSnapshot = std::shared_ptr<const LiveSetup>;

struct Service { const char *name, *url; int maxKbps; };
const std::vector<Service> &services();     // the last one is "other": the user types the address

// Stream keys: encrypted for this Windows user, or in a file only the user can read.
struct KeyStore {
    static QString load(const QString &service);
    static bool save(const QString &service, const QString &key); // empty = forget
};

// Position of a picture in the output; size is the uncropped one.
QTransform livePlacement(const LiveSource &, QSizeF size, QSize out);
QRectF liveCrop(const LiveSource &, QSizeF size);

} // namespace omc
