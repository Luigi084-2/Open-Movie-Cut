// SPDX-License-Identifier: GPL-3.0-or-later
// Compositing: how a clip mixes with what is below it, the look and the movement
// of texts, and drawn shapes. Lengths are fractions of the picture height, or of
// the size of the letters for a text.
#pragma once
#include "Object3D.h"
#include <QColor>
#include <QPointF>
#include <vector>

namespace omc {
struct Clip;

// Order known by effects.glsl.
enum class Blend { Normal, Darken, Multiply, ColourBurn, LinearBurn, Lighten, Screen, ColourDodge, Add, Overlay, SoftLight, HardLight, VividLight, LinearLight,
                   Difference, Exclusion, Subtract, Divide, Hue, Saturation, Colour, Luminosity };
struct BlendDef { Blend mode; const char *id, *name, *group; };
const std::vector<BlendDef> &blendDefs();

// The clip just above, on the next track, cuts this one out and is not shown itself.
enum class Matte { None, Alpha, AlphaInverted, Luma, LumaInverted };

struct TextStyle {
    int align = 1;                             // 0 left, 1 centre, 2 right
    bool italic = false;
    double tracking = 0, leading = 1;          // space between letters, height of the lines
    double outline = 0; QColor outlineColour{Qt::black};
    bool gradient = false; QColor colour2{0xff, 0x8a, 0x00}; double angle = 90; // 90: from top to bottom
    bool box = false; QColor boxColour{0, 0, 0, 170}; double boxPad = 0.35, boxRound = 0.2;
    bool operator==(const TextStyle &) const = default;
};
// Movement of the letters, words or lines, one after the other.
struct TextMotion {
    QString in, out, loop;                     // ids of textMoves(); empty = none
    int by = 0;                                // 0 letter, 1 word, 2 line, 3 everything together
    double time = 1;                           // seconds, for the whole text to come in or go out
    double strength = 0.5;                     // of the loop
    bool operator==(const TextMotion &) const = default;
    bool any() const { return !in.isEmpty() || !out.isEmpty() || !loop.isEmpty(); }
};
struct TextMove { const char *id, *name; bool loop; };
const std::vector<TextMove> &textMoves();

enum class ShapeKind { Rectangle, Ellipse, Polygon, Star, Heart, Bubble, Line, Free };
enum class ShapeFill { None, Plain, Linear, Radial };
struct Shape {
    ShapeKind kind = ShapeKind::Rectangle;
    double w = 0.4, h = 0.4;
    double round = 0;                          // corners, 0..1
    int sides = 5; double inner = 0.45;        // polygon and star
    ShapeFill fill = ShapeFill::Plain;
    QColor colour{0xff, 0x8a, 0x00}, colour2{0xd8, 0x2a, 0x6e}; double angle = 90;
    double stroke = 0; QColor strokeColour{Qt::white};
    double dash = 0;                           // length of the dashes, in widths of the line
    double from = 0, to = 1, shift = 0;        // part of the outline that is drawn
    bool head = false, shadow = false;         // arrow head at the end of an open line
    std::vector<QPointF> points;               // Free: in half sizes of the box, from its centre
    bool curved = true, closed = true;
    bool open() const { return kind == ShapeKind::Line || (kind == ShapeKind::Free && !closed); }
    bool operator==(const Shape &) const = default;
};
constexpr int kShapePoints = 64;

QJsonObject toJson(const TextStyle &); TextStyle textStyleFromJson(const QJsonObject &);
QJsonObject toJson(const TextMotion &); TextMotion textMotionFromJson(const QJsonObject &);
QJsonObject toJson(const Shape &);     Shape shapeFromJson(const QJsonObject &);

// Ready-made ones. fps: the movements are written as keys.
struct TextPreset { const char *id, *name; void (*apply)(Clip &); };
const std::vector<TextPreset> &textPresets();
struct ShapePreset { const char *id, *name; void (*apply)(Clip &, double fps); };
const std::vector<ShapePreset> &shapePresets();
void applyText(Clip &, const QString &id);     // keeps the words and the place in the film
QString styleText(const char *source);         // translates a name of these tables
QString shapeName(ShapeKind);

} // namespace omc
