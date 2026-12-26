// SPDX-License-Identifier: GPL-3.0-or-later
// Project data model: plain values, cheap to copy (Qt implicit sharing), so
// every worker thread can work on its own immutable snapshot without locks.
#pragma once
#include "Effects.h"
#include "Object3D.h"
#include "Style.h"
#include <QColor>
#include <QJsonObject>
#include <QSize>
#include <QString>
#include <QStringList>
#include <cstdint>
#include <map>
#include <memory>
#include <vector>

namespace omc {

// Sample rates offered for a project; the sound is mixed in 64-bit floating point.
inline constexpr int kSampleRates[] = {44100, 48000, 88200, 96000, 176400, 192000, 352800, 384000};
constexpr int kMaxFps = 120, kMaxSide = 8192;

struct Rational {
    int num = 25, den = 1;
    double value() const { return double(num) / den; }
    bool operator==(const Rational &) const = default;
};

enum class MediaKind { Video, Audio, Image, Model, Nest };

// What a clip shows between two pictures of its file: slow motion, or a project with more pictures per second.
enum class Fill { Repeat, Mix, Generate };
constexpr double kMinSpeed = 0.05, kMaxSpeed = 20;

enum class ClipKind { Media, Title, Adjust, Particles, Shape }; // Adjust: its settings apply to everything below

// One animated setting, see Curves.h.
struct CurveKey { int64_t frame = 0; double value = 0; Ease ease = Ease::Smooth; bool operator==(const CurveKey &) const = default; };
using Curve = std::vector<CurveKey>;           // sorted by frame

struct Clip {
    QString id;
    QString linkId;              // clips sharing a linkId are edited together
    ClipKind kind = ClipKind::Media;
    QString mediaId;
    QString camId;               // multicam it comes from; mediaId is then the chosen angle
    int64_t start = 0, length = 0; // timeline frames
    int64_t in = 0;              // offset in the source, in timeline frames at this speed
    double speed = 1;            // 0.5: twice as slow
    Curve ramp;                  // changes of speed inside the clip, see Retime.h
    double mirror = -1;          // played backwards from this second of the source; -1: forwards
    double still = -1;           // stopped on this second of the source
    bool keepPitch = true;       // sound at another speed: same pitch, or like a tape
    Fill fill = Fill::Repeat;
    int64_t fadeIn = 0, fadeOut = 0;
    double opacity = 1, volume = 1;
    double x = 0, y = 0;         // offset from centre, as a fraction of the frame
    double scale = 1, rotation = 0;
    QString text, font;
    double textSize = 0.09;      // fraction of the frame height
    QColor color = Qt::white;
    bool bold = true, shadow = true;
    TextStyle style;
    TextMotion motion;
    Ref<Shape> shape;            // set for drawn shapes only
    Blend blend = Blend::Normal; // with what is below
    Matte matte = Matte::None;
    Grade grade;
    Fx fx;
    Key key;
    Mask mask;
    Sound sound;
    Transition in_, out_;        // with the previous clip (or nothing), and at the end when alone
    std::vector<Tracker> trackers;
    QString followId;            // tracker this clip is attached to
    bool followScale = true, followRotation = false;
    QString lockId;              // tracker kept still in the picture
    ObjectRef object;            // set for 3D objects only
    Ref<Particles> particles;    // set for particles only
    std::map<QString, Curve> curves; // animated settings; the others keep their plain value
    int64_t end() const { return start + length; }
    double fadeGain(double frame) const; // 0..1
    bool operator==(const Clip &) const = default;
};

struct Track {
    QString id, name;
    bool video = true, muted = false, locked = false; // muted = hidden for video
    bool subtitles = false;      // its titles can be saved as subtitles
    std::vector<Clip> clips;     // sorted by start, never overlapping
    bool operator==(const Track &) const = default;
};

struct MediaItem {
    QString id, path;
    MediaKind kind = MediaKind::Video;
    int width = 0, height = 0;   // as displayed (rotation and pixel aspect applied)
    Rational fps{25, 1};
    double duration = 0;         // seconds, 0 for images
    bool hasAudio = false;
    int sampleRate = 0, bits = 0; // of the sound; bits = 0 for lossy codecs
    QString codec;               // sound codec, for display; description of a 3D object
    QString colour = "rec709";   // colours of the file, see ColourSpace.h
    int depth = 8;               // bits per channel of the picture
    bool sequence = false;       // numbered pictures; path is the first one
    QString title;               // of an edit used as a clip (Nest)
    Ref<std::vector<Track>> nest; // and what it contains; it has the format of the project
    // Seconds taken by its last picture: played backwards, the clip begins there.
    double lastPicture() const { return kind == MediaKind::Video || kind == MediaKind::Nest ? 1 / fps.value() : 0; }
    double unitHeight = 0.5;     // 3D: half height of the object when its largest side is 1
    // Position inside the file: numbered pictures carry no frame rate and are read at 25 per second.
    double fileTime(double seconds) const { return sequence ? seconds * fps.value() / 25 : seconds; }
    QString soundInfo() const;   // "FLAC · 32 bit / 384 kHz"
    QString name() const;
    bool operator==(const MediaItem &) const = default;
};

// Several recordings of the same moment. Offsets are in seconds, from a common origin.
struct Angle { QString mediaId; double offset = 0; bool operator==(const Angle &) const = default; };
struct Multicam {
    QString id, name;
    std::vector<Angle> angles;
    const Angle *find(const QString &mediaId) const { for (auto &a : angles) if (a.mediaId == mediaId) return &a; return nullptr; }
    bool operator==(const Multicam &) const = default;
};

struct Project {
    int width = 1920, height = 1080;
    Rational fps{25, 1};
    int sampleRate = 48000;
    bool hdr = false;            // Rec.2020 HLG instead of Rec.709
    std::vector<MediaItem> media;
    std::vector<Multicam> multicams;
    std::vector<Track> tracks;   // display order: top video track first, then audio
    // An edit used as a clip is being edited: its tracks are above, the film waits here.
    QStringList inside;          // the opened ones, the current one last
    Ref<std::vector<Track>> home;

    static Project createDefault();
    const MediaItem *findMedia(const QString &id) const;
    const Multicam *findMulticam(const QString &id) const;
    const Clip *findClip(const QString &id, int *track = nullptr) const;
    Clip *findClip(const QString &id, int *track = nullptr);
    int64_t duration() const;    // frames
    // Second of the file shown at a timeline frame.
    double sourceSeconds(const Clip &c, int64_t frame) const;
    int64_t sourceLength(const Clip &) const; // frames, INT64_MAX/4 when unlimited
    int64_t toFrames(double seconds) const;
    double toSeconds(int64_t frame) const { return double(frame) * fps.den / fps.num; }
    int64_t toSamples(int64_t frame) const { return frame * sampleRate * fps.den / fps.num; }
    bool operator==(const Project &) const = default;

    // projectDir makes media paths portable: a relative path is saved too.
    QJsonObject toJson(const QString &projectDir = {}) const;
    static bool fromJson(const QJsonObject &, Project &out, QString *error, const QString &projectDir = {});
};

using Snapshot = std::shared_ptr<const Project>;

QString newId();
QString timecode(int64_t frame, Rational fps);

} // namespace omc
