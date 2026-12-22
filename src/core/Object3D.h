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

struct Object3D {
    Pose pose;                                 // used while there is no key
    std::vector<PoseKey> keys;                 // sorted by frame
    Path3D path;
    std::vector<Paint> paints;                 // the last one wins
    bool zUp = true;                           // CAD files point up along Z
    int light = 0;
    double lightAngle = -40, lightHeight = 50, lightPower = 1, softness = 0.4;
    bool shadow = true;
    double shadowPower = 0.6, reflection = 0, ground = -0.3; // height of the invisible floor
    double tilt = 12, fov = 30;                // camera: degrees above the horizon, vertical angle
    bool motionBlur = true;
    bool operator==(const Object3D &) const = default;

    Pose poseAt(double frame) const;           // keys only
    QMatrix4x4 matrixAt(double frame) const;   // unit object -> world, path included
    double pathProgress(double frame) const;   // 0..1
    void setPose(double frame, const Pose &);  // on the key at this frame (created if needed), or on the object itself
    void paint(Scope, int target, const Material &);
    bool animated() const { return !keys.empty() || path.points.size() > 1; }
    void shiftTime(int64_t frames);
    void stretchTime(double factor);
};

// Copy-on-write value: a clip stays cheap to copy.
class ObjectRef {
public:
    explicit operator bool() const { return bool(m); }
    const Object3D &operator*() const { return *m; }
    const Object3D *operator->() const { return m.get(); }
    template <class F> void edit(F f) { auto o = m ? std::make_shared<Object3D>(*m) : std::make_shared<Object3D>(); f(*o); m = std::move(o); }
    void set(Object3D o) { m = std::make_shared<const Object3D>(std::move(o)); }
    bool operator==(const ObjectRef &o) const { return m == o.m || (m && o.m && *m == *o.m); }
private:
    std::shared_ptr<const Object3D> m;
};

struct AnimationPreset { const char *id, *name; };
const std::vector<AnimationPreset> &animationPresets();
// Replaces the keys by a ready-made animation over [from, to], around the current pose.
void applyAnimation(Object3D &, const QString &id, int64_t from, int64_t to, double fps);

QString objectText(const char *source);        // translates a name of these tables
QJsonObject toJson(const Object3D &);
Object3D objectFromJson(const QJsonObject &);

} // namespace omc
