// SPDX-License-Identifier: GPL-3.0-or-later
// Settings of a 3D object placed in the picture: position, animation, path,
// materials and lighting. Lengths are fractions of the picture height, angles
// are in degrees, times are in frames of the source (Clip::in + time in the clip).
#pragma once
#include <QColor>
#include <QJsonObject>
#include <QMatrix4x4>
#include <QString>
#include <QVector3D>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace omc {

struct Pose {
    double x = 0, y = 0, z = 0;                // right, up, towards the camera
    double rx = 0, ry = 0, rz = 0;             // applied in the order Y, X, Z
    double scale = 0.6;                        // largest side of the object
    bool operator==(const Pose &) const = default;
};

enum class Ease { Linear, Smooth, Hold, Bounce };
double eased(double t, Ease);

struct PoseKey { int64_t frame = 0; Pose pose; Ease ease = Ease::Smooth; bool operator==(const PoseKey &) const = default; };

struct Path3D {
    std::vector<QVector3D> points;             // smooth curve through them, added to the position
    bool closed = false, orient = true;        // orient: the object looks where it goes
    int64_t from = 0, to = 0;                  // when it is travelled
    int loops = 1;
    Ease ease = Ease::Smooth;
    bool operator==(const Path3D &) const = default;
    QVector3D at(double u) const;              // 0..1, at constant speed
    QVector3D direction(double u) const;
};

struct Material {
    QColor colour{200, 205, 212};
    double metal = 0, rough = 0.35, coat = 0, glass = 0, glow = 0;
    int pattern = 0;                           // see kPatterns and trace.glsl
    double patternSize = 1;
    bool operator==(const Material &) const = default;
};
struct MaterialPreset { const char *id, *name, *group; Material material; };
const std::vector<MaterialPreset> &materialPresets();
inline constexpr const char *kPatterns[] = {QT_TRANSLATE_NOOP("Object3D", "Plain"), QT_TRANSLATE_NOOP("Object3D", "Brushed"), QT_TRANSLATE_NOOP("Object3D", "Metal flakes"),
    QT_TRANSLATE_NOOP("Object3D", "Wood"), QT_TRANSLATE_NOOP("Object3D", "Carbon fibre"), QT_TRANSLATE_NOOP("Object3D", "Marble"), QT_TRANSLATE_NOOP("Object3D", "Grainy"),
    QT_TRANSLATE_NOOP("Object3D", "3D print layers")};

enum class Scope { Object, Part, Surface };
struct Paint { Scope scope = Scope::Object; int target = 0; Material material; bool operator==(const Paint &) const = default; };

inline constexpr const char *kLights[] = {QT_TRANSLATE_NOOP("Object3D", "Photo studio"), QT_TRANSLATE_NOOP("Object3D", "Daylight"), QT_TRANSLATE_NOOP("Object3D", "Sunset"),
    QT_TRANSLATE_NOOP("Object3D", "Neon night"), QT_TRANSLATE_NOOP("Object3D", "Soft and even")};

// A movement of the file played from a given time: idle, walk, run…
struct Act {
    int64_t frame = 0;
    QString file, name;                        // file: empty = the object's own. name: kNoMove = stands still
    double speed = 1;
    bool loop = true;
    bool operator==(const Act &) const = default;
};
inline constexpr const char *kNoMove = "-";

// One object of the scene.
struct Actor {
    Pose pose;                                 // used while there is no key
    std::vector<PoseKey> keys;                 // sorted by frame
    Path3D path;
    std::vector<Paint> paints;                 // the last one wins
    bool zUp = true;                           // CAD files point up along Z
    std::vector<Act> acts;                     // sorted by frame; none = the first movement of the file, again and again
    double blend = 0.3;                        // seconds to go from one movement to the next
    bool inPlace = false;                      // walks on the spot
    bool operator==(const Actor &) const = default;

    Pose poseAt(double frame) const;           // keys only
    QMatrix4x4 matrixAt(double frame) const;   // unit object -> world, path included
    double pathProgress(double frame) const;   // 0..1
    void setPose(double frame, const Pose &);  // on the key at this frame (created if needed), or on the object itself
    void paint(Scope, int target, const Material &);
    bool animated() const { return !keys.empty() || path.points.size() > 1; }
    void shiftTime(int64_t frames);
    void stretchTime(double factor);
    void setAct(int64_t frame, Act);           // replaces the one at this frame, or the only one when it starts later
};
struct Extra : Actor { QString mediaId; bool operator==(const Extra &) const = default; };

// The camera turns around a point. At distance 1 the frame is one unit high there,
// whatever the angle of view: changing only the angle is the "vertigo" effect.
struct Camera3D {
    double turn = 0, tilt = 12, roll = 0;      // degrees; tilt: above the horizon
    double x = 0, y = 0, z = 0;                // point looked at
    double distance = 1, fov = 30;
    double blur = 0, focus = 0;                // 0..1; what is sharp, from the point looked at, towards the camera
    bool operator==(const Camera3D &) const = default;
};
struct CameraKey { int64_t frame = 0; Camera3D camera; Ease ease = Ease::Smooth; bool operator==(const CameraKey &) const = default; };

struct Object3D : Actor {
    std::vector<Extra> extras;                 // the other objects of the scene
    int light = 0;
    double lightAngle = -40, lightHeight = 50, lightPower = 1, softness = 0.4;
    bool shadow = true;
    double shadowPower = 0.6, reflection = 0, ground = -0.3; // height of the invisible floor
    Camera3D camera;                           // used while there is no key
    std::vector<CameraKey> cameraKeys;
    double shake = 0;                          // held by hand, 0..1
    bool motionBlur = true;
    bool backdrop = false;                     // the surroundings and the floor are seen
    QColor floor{120, 122, 128};
    bool operator==(const Object3D &) const = default;

    int actors() const { return 1 + int(extras.size()); }
    const Actor &actor(int i) const { return i > 0 && i < actors() ? static_cast<const Actor &>(extras[size_t(i - 1)]) : static_cast<const Actor &>(*this); }
    Actor &actor(int i) { return const_cast<Actor &>(std::as_const(*this).actor(i)); }
    Camera3D cameraAt(double frame, double fps = 0) const; // fps: with the shaking
    void setCamera(double frame, const Camera3D &);
    void shiftTime(int64_t frames);
    void stretchTime(double factor);
};

// Copy-on-write value: a clip stays cheap to copy.
template <class T> class Ref {
public:
    explicit operator bool() const { return bool(m); }
    const T &operator*() const { return *m; }
    const T *operator->() const { return m.get(); }
    template <class F> void edit(F f) { auto o = m ? std::make_shared<T>(*m) : std::make_shared<T>(); f(*o); m = std::move(o); }
    void set(T o) { m = std::make_shared<const T>(std::move(o)); }
    bool operator==(const Ref &o) const { return m == o.m || (m && o.m && *m == *o.m); }
private:
    std::shared_ptr<const T> m;
};
using ObjectRef = Ref<Object3D>;

struct AnimationPreset { const char *id, *name; };
const std::vector<AnimationPreset> &animationPresets();
// Replaces the keys by a ready-made animation over [from, to], around the current pose.
void applyAnimation(Actor &, const QString &id, int64_t from, int64_t to, double fps);

const std::vector<AnimationPreset> &cameraPresets();
void applyCamera(Object3D &, const QString &id, int64_t from, int64_t to);

QString objectText(const char *source);        // translates a name of these tables
QJsonObject toJson(const Object3D &);
Object3D objectFromJson(const QJsonObject &);

} // namespace omc
