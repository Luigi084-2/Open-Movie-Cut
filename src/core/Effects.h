// SPDX-License-Identifier: GPL-3.0-or-later
// Settings of the effects a clip can carry. Defaults mean "untouched".
#pragma once
#include <QJsonObject>
#include <QPointF>
#include <QString>
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace omc {

using Rgb = std::array<double, 3>;

struct Grade {
    double exposure = 0;                       // stops
    double contrast = 0, highlights = 0, shadows = 0, whites = 0, blacks = 0, temperature = 0, tint = 0; // -1..1
    double saturation = 1, vibrance = 0, hue = 0; // hue in degrees
    Rgb lift{0, 0, 0}, gamma{1, 1, 1}, gain{1, 1, 1};
    double vignette = 0, sharpen = 0, grain = 0, denoise = 0;
    QString lut; double lutMix = 1;
    bool operator==(const Grade &) const = default;
    bool neutral() const { return *this == Grade(); }
};

// Picture effects, all from 0 (off) to 1.
struct Fx {
    double blur = 0, glow = 0, aberration = 0, pixels = 0, glitch = 0, wave = 0;
    bool operator==(const Fx &) const = default;
    bool neutral() const { return *this == Fx(); }
};
struct FxPreset { const char *id, *name; Fx fx; };
const std::vector<FxPreset> &fxPresets();

// Particles. Nothing is simulated step by step: the place of each one is computed from its
// birth, so any frame can be shown directly and the preview always matches the export.
// Lengths are fractions of the picture height, times are in seconds.
enum class Sprite { Soft, Disc, Flake, Smoke, Square, Star, Bubble, Leaf, Heart };
struct Particles {
    QString preset;
    Sprite sprite = Sprite::Soft;
    double w = 0, h = 0;                       // emitter, fractions of the picture around the position of the clip
    double rate = 60;                          // per second, or per burst
    double every = 0;                          // seconds between bursts, 0: continuous
    double life = 2, lifeVar = 0.3;
    double size = 0.02, sizeVar = 0.4, sizeEnd = 1; // sizeEnd: ratio at the end of the life
    double speed = 0.3, speedVar = 0.4, angle = 90, spread = 40; // 90: upwards
    double gravity = 0, drag = 0, wind = 0, turbulence = 0, spin = 0;
    double opacity = 1, fadeIn = 0.1, fadeOut = 0.3; // fades: parts of the life
    double additive = 0;                       // 1: light, 0: matter
    double streak = 0;                         // stretched along the movement: shutter time in seconds
    std::array<int, 3> colours{0xffffff, 0xffffff, 0xffffff}; // birth, middle, end
    double colourVar = 0;                      // random hue, 1: every colour
    bool warm = false;                         // already there when the clip starts
    int seed = 1;
    bool operator==(const Particles &) const = default;
};
struct ParticlePreset { const char *id, *name; Particles p; double x, y; };
const std::vector<ParticlePreset> &particlePresets();

// Removes a background of one colour (green screen).
struct Key {
    bool on = false;
    int colour = 0x00b140;                     // 0xRRGGBB
    double tolerance = 0.18, softness = 0.08, spill = 0.7; // spill: green cast removed from the subject
    int mode = 0;                              // 0 a colour, 1 what is dark, 2 what is light
    double choke = 0, edge = 0;                // -1..1: wider or tighter outline; 0..1: softer
    double black = 0, white = 1;               // cleaning: under and over these, entirely gone or kept
    bool show = false;                         // preview only: the outline itself, in black and white
    bool operator==(const Key &) const = default;
};

// Closed line through points: straight, or smooth. At most `most` points come out.
std::vector<QPointF> outlineOf(const std::vector<QPointF> &, bool curved, int most);

// Area drawn on the picture, in fractions of the source.
enum class MaskShape { None, Rectangle, Ellipse, Free };
constexpr int kMaskPoints = 32;
struct Mask {
    MaskShape shape = MaskShape::None;
    double x = 0.5, y = 0.5, w = 0.5, h = 0.5, rotation = 0, feather = 0.15; // feather: fraction of the smallest side
    bool invert = false, colourOnly = true;    // colourOnly: limits the colour settings; otherwise cuts the picture out
    QString followId;                          // tracker of the same clip that moves it
    std::vector<QPointF> points;               // Free: in half sizes of the box, from its centre
    bool curved = true;                        // smooth outline through the points
    std::vector<QPointF> outline() const;      // what is really drawn, at most 64 points
    bool operator==(const Mask &) const = default;
};

struct Sound {
    std::array<double, 5> eq{0, 0, 0, 0, 0};   // dB at kEqFreq
    double lowCut = 0, highCut = 0;            // Hz, 0 = off
    double gate = -90;                         // dB, -90 = off
    double threshold = 0, ratio = 3, makeup = 0; // compressor, 0 dB = off
    double reverb = 0, pan = 0;                // 0..1, -1..1
    double gain = 0;                           // dB, set by loudness matching
    bool operator==(const Sound &) const = default;
    bool neutral() const { return *this == Sound(); }
};
inline constexpr double kEqFreq[5] = {80, 250, 1000, 4000, 12000};

struct Transition {
    QString type;                              // empty = none
    int64_t length = 0;                        // frames
    bool operator==(const Transition &) const = default;
};

// Motion of a tracked object, in fractions of the source picture.
struct TrackPoint { double x = 0, y = 0, w = 0, h = 0, rotation = 0; bool operator==(const TrackPoint &) const = default; };
struct Motion {
    double fps = 25;
    int64_t first = 0;                         // source frame of points[0]
    std::vector<TrackPoint> points;
    bool operator==(const Motion &) const = default;
    TrackPoint at(double sourceSeconds) const; // interpolated, clamped to the ends
    // The object went out of the picture before the first point, after the last one.
    bool outBefore = false, outAfter = false;
    bool visible(double sourceSeconds) const;  // false once it is out
};

enum class Hide { None, Pixelate, Blur, Black };
struct Tracker {
    QString id, name;
    std::shared_ptr<const Motion> motion;      // shared: copying a project stays cheap
    Hide hide = Hide::None;
    double amount = 0.5, grow = 1.15;
    MaskShape shape = MaskShape::Rectangle;    // what is followed, and hidden
    std::vector<QPointF> points;               // Free: in half sizes of the box, from its centre
    bool curved = true;
    bool operator==(const Tracker &o) const
    {
        return id == o.id && name == o.name && hide == o.hide && amount == o.amount && grow == o.grow && shape == o.shape && points == o.points && curved == o.curved
            && (motion == o.motion || (motion && o.motion && *motion == *o.motion));
    }
};

QJsonObject toJson(const Grade &);  Grade gradeFromJson(const QJsonObject &);
QJsonObject toJson(const Fx &);     Fx fxFromJson(const QJsonObject &);
QJsonObject toJson(const Particles &); Particles particlesFromJson(const QJsonObject &);
QJsonObject toJson(const Mask &);   Mask maskFromJson(const QJsonObject &);
QJsonObject toJson(const Key &);    Key keyFromJson(const QJsonObject &);
QJsonObject toJson(const Sound &);  Sound soundFromJson(const QJsonObject &);
QJsonObject toJson(const Tracker &); Tracker trackerFromJson(const QJsonObject &);

// ---- ready-made choices

struct TransitionDef { const char *id, *name, *group; int shader; double dx, dy; };
const std::vector<TransitionDef> &transitionDefs();
const TransitionDef *findTransition(const QString &id);
QString transitionName(const QString &id);     // translated

struct Look { const char *id, *name; Grade grade; };
const std::vector<Look> &looks();
struct SoundPreset { const char *id, *name; Sound sound; };
const std::vector<SoundPreset> &soundPresets();
QString effectText(const char *source);        // translates a name of these tables

} // namespace omc
