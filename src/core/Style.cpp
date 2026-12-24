// SPDX-License-Identifier: GPL-3.0-or-later
#include "Model.h"
#include <QCoreApplication>
#include <QJsonArray>
#include <algorithm>
#include <cmath>

namespace omc {

QString styleText(const char *s) { return QCoreApplication::translate("Style", s); }
const std::vector<BlendDef> &blendDefs()
{
    static const std::vector<BlendDef> v = {
        {Blend::Normal, "normal", QT_TRANSLATE_NOOP("Style", "Normal"), QT_TRANSLATE_NOOP("Style", "Normal")},
        {Blend::Darken, "darken", QT_TRANSLATE_NOOP("Style", "Darken"), QT_TRANSLATE_NOOP("Style", "Darker")}, {Blend::Multiply, "multiply", QT_TRANSLATE_NOOP("Style", "Multiply"), QT_TRANSLATE_NOOP("Style", "Darker")}, {Blend::ColourBurn, "colourBurn", QT_TRANSLATE_NOOP("Style", "Colour burn"), QT_TRANSLATE_NOOP("Style", "Darker")}, {Blend::LinearBurn, "linearBurn", QT_TRANSLATE_NOOP("Style", "Linear burn"), QT_TRANSLATE_NOOP("Style", "Darker")},
        {Blend::Lighten, "lighten", QT_TRANSLATE_NOOP("Style", "Lighten"), QT_TRANSLATE_NOOP("Style", "Lighter")}, {Blend::Screen, "screen", QT_TRANSLATE_NOOP("Style", "Screen"), QT_TRANSLATE_NOOP("Style", "Lighter")}, {Blend::ColourDodge, "colourDodge", QT_TRANSLATE_NOOP("Style", "Colour dodge"), QT_TRANSLATE_NOOP("Style", "Lighter")}, {Blend::Add, "add", QT_TRANSLATE_NOOP("Style", "Add (light)"), QT_TRANSLATE_NOOP("Style", "Lighter")},
        {Blend::Overlay, "overlay", QT_TRANSLATE_NOOP("Style", "Overlay"), QT_TRANSLATE_NOOP("Style", "Contrast")}, {Blend::SoftLight, "softLight", QT_TRANSLATE_NOOP("Style", "Soft light"), QT_TRANSLATE_NOOP("Style", "Contrast")}, {Blend::HardLight, "hardLight", QT_TRANSLATE_NOOP("Style", "Hard light"), QT_TRANSLATE_NOOP("Style", "Contrast")}, {Blend::VividLight, "vividLight", QT_TRANSLATE_NOOP("Style", "Vivid light"), QT_TRANSLATE_NOOP("Style", "Contrast")}, {Blend::LinearLight, "linearLight", QT_TRANSLATE_NOOP("Style", "Linear light"), QT_TRANSLATE_NOOP("Style", "Contrast")},
        {Blend::Difference, "difference", QT_TRANSLATE_NOOP("Style", "Difference"), QT_TRANSLATE_NOOP("Style", "Comparison")}, {Blend::Exclusion, "exclusion", QT_TRANSLATE_NOOP("Style", "Exclusion"), QT_TRANSLATE_NOOP("Style", "Comparison")}, {Blend::Subtract, "subtract", QT_TRANSLATE_NOOP("Style", "Subtract"), QT_TRANSLATE_NOOP("Style", "Comparison")}, {Blend::Divide, "divide", QT_TRANSLATE_NOOP("Style", "Divide"), QT_TRANSLATE_NOOP("Style", "Comparison")},
        {Blend::Hue, "hue", QT_TRANSLATE_NOOP("Style", "Hue"), QT_TRANSLATE_NOOP("Style", "Colour")}, {Blend::Saturation, "saturation", QT_TRANSLATE_NOOP("Style", "Saturation"), QT_TRANSLATE_NOOP("Style", "Colour")}, {Blend::Colour, "colour", QT_TRANSLATE_NOOP("Style", "Colour"), QT_TRANSLATE_NOOP("Style", "Colour")}, {Blend::Luminosity, "luminosity", QT_TRANSLATE_NOOP("Style", "Luminosity"), QT_TRANSLATE_NOOP("Style", "Colour")}};
    return v;
}

const std::vector<TextMove> &textMoves()
{
    static const std::vector<TextMove> v = {
        {"fade", QT_TRANSLATE_NOOP("Style", "Fade"), false}, {"rise", QT_TRANSLATE_NOOP("Style", "Rise"), false}, {"drop", QT_TRANSLATE_NOOP("Style", "Drop"), false}, {"left", QT_TRANSLATE_NOOP("Style", "From the left"), false}, {"right", QT_TRANSLATE_NOOP("Style", "From the right"), false}, {"pop", QT_TRANSLATE_NOOP("Style", "Pop"), false}, {"zoom", QT_TRANSLATE_NOOP("Style", "Zoom"), false},
        {"type", QT_TRANSLATE_NOOP("Style", "Typewriter"), false}, {"turn", QT_TRANSLATE_NOOP("Style", "Turn"), false}, {"flip", QT_TRANSLATE_NOOP("Style", "Flip"), false}, {"reveal", QT_TRANSLATE_NOOP("Style", "Out of a line"), false}, {"scatter", QT_TRANSLATE_NOOP("Style", "Scattered"), false},
        {"wave", QT_TRANSLATE_NOOP("Style", "Wave"), true}, {"shake", QT_TRANSLATE_NOOP("Style", "Shake"), true}, {"pulse", QT_TRANSLATE_NOOP("Style", "Pulse"), true}, {"swing", QT_TRANSLATE_NOOP("Style", "Swing"), true}, {"float", QT_TRANSLATE_NOOP("Style", "Float"), true}};
    return v;
}

QString shapeName(ShapeKind k)
{
    static const char *n[] = {QT_TRANSLATE_NOOP("Style", "Rectangle"), QT_TRANSLATE_NOOP("Style", "Ellipse"), QT_TRANSLATE_NOOP("Style", "Polygon"), QT_TRANSLATE_NOOP("Style", "Star"), QT_TRANSLATE_NOOP("Style", "Heart"), QT_TRANSLATE_NOOP("Style", "Speech bubble"), QT_TRANSLATE_NOOP("Style", "Line"), QT_TRANSLATE_NOOP("Style", "Drawn by hand")};
    return styleText(n[int(k)]);
}

// ---------------------------------------------------------------- files

static QString name(const QColor &c) { return c.name(QColor::HexArgb); }
static QColor colour(const QJsonValue &v, QColor def) { const QColor c(v.toString()); return c.isValid() ? c : def; }
static double num(const QJsonObject &o, const char *k, double def, double lo, double hi) { const double v = o[k].toDouble(def); return std::isfinite(v) ? std::clamp(v, lo, hi) : def; }

QJsonObject toJson(const TextStyle &s)
{
    return {{"align", s.align}, {"italic", s.italic}, {"tracking", s.tracking}, {"leading", s.leading}, {"outline", s.outline}, {"outlineColour", name(s.outlineColour)},
        {"gradient", s.gradient}, {"colour2", name(s.colour2)}, {"angle", s.angle}, {"box", s.box}, {"boxColour", name(s.boxColour)}, {"boxPad", s.boxPad}, {"boxRound", s.boxRound}};
}
TextStyle textStyleFromJson(const QJsonObject &o)
{
    TextStyle s;
    s.align = std::clamp(o["align"].toInt(1), 0, 2); s.italic = o["italic"].toBool();
    s.tracking = num(o, "tracking", 0, -1, 10); s.leading = num(o, "leading", 1, 0.2, 10);
    s.outline = num(o, "outline", 0, 0, 1); s.outlineColour = colour(o["outlineColour"], s.outlineColour);
    s.gradient = o["gradient"].toBool(); s.colour2 = colour(o["colour2"], s.colour2); s.angle = num(o, "angle", 90, -3600, 3600);
    s.box = o["box"].toBool(); s.boxColour = colour(o["boxColour"], s.boxColour); s.boxPad = num(o, "boxPad", 0.35, 0, 5); s.boxRound = num(o, "boxRound", 0.2, 0, 1);
    return s;
}
QJsonObject toJson(const TextMotion &m) { return {{"in", m.in}, {"out", m.out}, {"loop", m.loop}, {"by", m.by}, {"time", m.time}, {"strength", m.strength}}; }
TextMotion textMotionFromJson(const QJsonObject &o)
{
    TextMotion m;
    m.in = o["in"].toString(); m.out = o["out"].toString(); m.loop = o["loop"].toString();
    m.by = std::clamp(o["by"].toInt(), 0, 3); m.time = num(o, "time", 1, 0.02, 600); m.strength = num(o, "strength", 0.5, 0, 1);
    return m;
}
QJsonObject toJson(const Shape &s)
{
    QJsonObject o{{"kind", int(s.kind)}, {"w", s.w}, {"h", s.h}, {"round", s.round}, {"sides", s.sides}, {"inner", s.inner}, {"fill", int(s.fill)}, {"colour", name(s.colour)}, {"colour2", name(s.colour2)}, {"angle", s.angle},
        {"stroke", s.stroke}, {"strokeColour", name(s.strokeColour)}, {"dash", s.dash}, {"from", s.from}, {"to", s.to}, {"shift", s.shift}, {"head", s.head}, {"shadow", s.shadow}, {"curved", s.curved}, {"closed", s.closed}};
    if (!s.points.empty()) { QJsonArray a; for (auto &q : s.points) { a.append(q.x()); a.append(q.y()); } o["points"] = a; }
    return o;
}
Shape shapeFromJson(const QJsonObject &o)
{
    Shape s;
    s.kind = ShapeKind(std::clamp(o["kind"].toInt(), 0, int(ShapeKind::Free)));
    s.w = num(o, "w", 0.4, 0.001, 20); s.h = num(o, "h", 0.4, 0.001, 20); s.round = num(o, "round", 0, 0, 1);
    s.sides = std::clamp(o["sides"].toInt(5), 3, 60); s.inner = num(o, "inner", 0.45, 0.02, 1);
    s.fill = ShapeFill(std::clamp(o["fill"].toInt(1), 0, 3)); s.colour = colour(o["colour"], s.colour); s.colour2 = colour(o["colour2"], s.colour2); s.angle = num(o, "angle", 90, -3600, 3600);
    s.stroke = num(o, "stroke", 0, 0, 1); s.strokeColour = colour(o["strokeColour"], s.strokeColour); s.dash = num(o, "dash", 0, 0, 50);
    s.from = num(o, "from", 0, 0, 1); s.to = num(o, "to", 1, 0, 1); s.shift = num(o, "shift", 0, -100, 100);
    s.head = o["head"].toBool(); s.shadow = o["shadow"].toBool(); s.curved = o["curved"].toBool(true); s.closed = o["closed"].toBool(true);
    const auto a = o["points"].toArray();
    for (int i = 0; i + 1 < a.size() && int(s.points.size()) < kShapePoints; i += 2) s.points.push_back({std::clamp(a[i].toDouble(), -100.0, 100.0), std::clamp(a[i + 1].toDouble(), -100.0, 100.0)});
    if (s.kind == ShapeKind::Free && s.points.size() < 2) s.kind = ShapeKind::Rectangle;
    return s;
}

// ---------------------------------------------------------------- ready-made texts

const std::vector<TextPreset> &textPresets()
{
    static const std::vector<TextPreset> v = {
        {"plain", QT_TRANSLATE_NOOP("Style", "Plain"), [](Clip &) {}},
        {"fade", QT_TRANSLATE_NOOP("Style", "Gentle"), [](Clip &c) { c.motion.in = c.motion.out = "fade"; c.motion.by = 1; }},
        {"type", QT_TRANSLATE_NOOP("Style", "Typewriter"), [](Clip &c) { c.motion.in = "type"; c.motion.time = 1.6; c.shadow = false; c.font = "monospace"; }},
        {"pop", QT_TRANSLATE_NOOP("Style", "Popping letters"), [](Clip &c) { c.motion.in = "pop"; c.motion.out = "pop"; c.motion.time = .9; }},
        {"cinema", QT_TRANSLATE_NOOP("Style", "Cinema"), [](Clip &c) { c.motion.in = c.motion.out = "fade"; c.motion.by = 0; c.motion.time = 1.8; c.style.tracking = .32; c.bold = false; c.shadow = false; c.textSize = .06; }},
        {"lower", QT_TRANSLATE_NOOP("Style", "Name banner"), [](Clip &c) { c.motion.in = "reveal"; c.motion.out = "reveal"; c.motion.by = 2; c.motion.time = .7; c.style.box = true; c.style.boxColour = QColor(0x12, 0x10, 0x22, 225); c.style.boxPad = .45; c.style.boxRound = .15; c.style.align = 0; c.shadow = false; c.textSize = .05; c.x = -.24; c.y = .34; }},
        {"viral", QT_TRANSLATE_NOOP("Style", "Punchy"), [](Clip &c) { c.color = QColor(0xff, 0xe6, 0x00); c.style.outline = .09; c.motion.in = "pop"; c.motion.by = 1; c.motion.time = .6; c.textSize = .13; }},
        {"neon", QT_TRANSLATE_NOOP("Style", "Neon"), [](Clip &c) { c.color = QColor(0x7d, 0xf9, 0xff); c.style.outline = .03; c.style.outlineColour = QColor(0x00, 0x8c, 0xff); c.fx.glow = 1; c.shadow = false; c.motion.in = "fade"; c.motion.by = 0; c.motion.loop = "pulse"; c.motion.strength = .15; }},
        {"gold", QT_TRANSLATE_NOOP("Style", "Gold"), [](Clip &c) { c.color = QColor(0xff, 0xf0, 0xb0); c.style.gradient = true; c.style.colour2 = QColor(0xb8, 0x72, 0x12); c.style.outline = .02; c.style.outlineColour = QColor(0x5a, 0x34, 0x06); c.motion.in = "zoom"; c.motion.out = "fade"; c.motion.by = 3; }},
        {"wave", QT_TRANSLATE_NOOP("Style", "Wave"), [](Clip &c) { c.motion.in = "rise"; c.motion.loop = "wave"; c.style.gradient = true; c.color = QColor(0x00, 0xe5, 0xff); c.style.colour2 = QColor(0x7a, 0x4d, 0xff); }},
        {"reveal", QT_TRANSLATE_NOOP("Style", "Out of a line"), [](Clip &c) { c.motion.in = c.motion.out = "reveal"; c.motion.by = 1; c.shadow = false; }},
        {"scatter", QT_TRANSLATE_NOOP("Style", "Scattered letters"), [](Clip &c) { c.motion.in = c.motion.out = "scatter"; c.motion.time = 1.4; }},
        {"comic", QT_TRANSLATE_NOOP("Style", "Comic"), [](Clip &c) { c.color = Qt::white; c.style.outline = .1; c.style.outlineColour = QColor(0xd8, 0x1e, 0x5b); c.style.italic = true; c.motion.in = "drop"; c.motion.loop = "swing"; c.motion.strength = .3; }}};
    return v;
}

void applyText(Clip &c, const QString &id)
{
    for (auto &p : textPresets()) {
        if (id != QLatin1String(p.id)) continue;
        const Clip d;
        c.style = {}; c.motion = {}; c.fx = {}; c.color = d.color; c.shadow = d.shadow; c.bold = d.bold; c.font = d.font; c.textSize = d.textSize;
        for (auto *k : {"textSize", "tracking", "leading", "outline"}) c.curves.erase(k);
        p.apply(c);
        c.motion.time = std::max(.1, c.motion.time);
        return;
    }
}

// ---------------------------------------------------------------- ready-made shapes

static void key(Clip &c, const char *id, std::initializer_list<CurveKey> k)
{
    Curve v(k);
    for (auto &x : v) x.frame += c.in;
    c.curves[id] = v;
}
static Shape line(double w, double stroke, QColor k) { Shape s; s.kind = ShapeKind::Line; s.w = w; s.h = .001; s.fill = ShapeFill::None; s.stroke = stroke; s.strokeColour = k; return s; }

const std::vector<ShapePreset> &shapePresets()
{
    static const QColor orange(0xff, 0x8a, 0x00), pink(0xd8, 0x2a, 0x6e), cyan(0x00, 0xd4, 0xf5), yellow(0xff, 0xd6, 0x00);
    static const std::vector<ShapePreset> v = {
        {"rect", QT_TRANSLATE_NOOP("Style", "Rectangle"), [](Clip &c, double) { Shape s; s.w = .6; s.h = .34; c.shape.set(s); }},
        {"round", QT_TRANSLATE_NOOP("Style", "Rounded rectangle"), [](Clip &c, double) { Shape s; s.w = .6; s.h = .34; s.round = .4; s.colour = cyan; c.shape.set(s); }},
        {"ellipse", QT_TRANSLATE_NOOP("Style", "Disc"), [](Clip &c, double) { Shape s; s.kind = ShapeKind::Ellipse; s.colour = pink; c.shape.set(s); }},
        {"triangle", QT_TRANSLATE_NOOP("Style", "Triangle"), [](Clip &c, double) { Shape s; s.kind = ShapeKind::Polygon; s.sides = 3; s.colour = yellow; c.shape.set(s); }},
        {"hexagon", QT_TRANSLATE_NOOP("Style", "Hexagon"), [](Clip &c, double) { Shape s; s.kind = ShapeKind::Polygon; s.sides = 6; s.colour = cyan; c.shape.set(s); }},
        {"star", QT_TRANSLATE_NOOP("Style", "Star"), [](Clip &c, double) { Shape s; s.kind = ShapeKind::Star; s.colour = yellow; c.shape.set(s); }},
        {"badge", QT_TRANSLATE_NOOP("Style", "Badge"), [](Clip &c, double) { Shape s; s.kind = ShapeKind::Star; s.sides = 18; s.inner = .84; s.colour = pink; s.fill = ShapeFill::Linear; s.colour2 = orange; c.shape.set(s); }},
        {"heart", QT_TRANSLATE_NOOP("Style", "Heart"), [](Clip &c, double) { Shape s; s.kind = ShapeKind::Heart; s.colour = pink; c.shape.set(s); }},
        {"bubble", QT_TRANSLATE_NOOP("Style", "Speech bubble"), [](Clip &c, double) { Shape s; s.kind = ShapeKind::Bubble; s.w = .6; s.h = .42; s.round = .4; s.colour = Qt::white; s.shadow = true; c.shape.set(s); }},
        {"back", QT_TRANSLATE_NOOP("Style", "Gradient background"), [](Clip &c, double) { Shape s; s.w = 2.42; s.h = 1.02; s.fill = ShapeFill::Linear; s.colour = QColor(0x24, 0x10, 0x5c); s.colour2 = QColor(0xd8, 0x2a, 0x6e); c.shape.set(s); }},
        {"circle", QT_TRANSLATE_NOOP("Style", "Circle being drawn"), [](Clip &c, double f) { Shape s; s.kind = ShapeKind::Ellipse; s.fill = ShapeFill::None; s.stroke = .018; s.strokeColour = QColor(0xff, 0x30, 0x40); c.shape.set(s); key(c, "sTo", {{0, 0}, {std::llround(f * .8), 1}}); }},
        {"frame", QT_TRANSLATE_NOOP("Style", "Frame being drawn"), [](Clip &c, double f) { Shape s; s.w = .9; s.h = .5; s.fill = ShapeFill::None; s.stroke = .012; c.shape.set(s); key(c, "sTo", {{0, 0}, {std::llround(f * 1.2), 1}}); }},
        {"arrow", QT_TRANSLATE_NOOP("Style", "Arrow being drawn"), [](Clip &c, double f) { Shape s = line(.6, .026, yellow); s.head = true; c.shape.set(s); key(c, "sTo", {{0, 0}, {std::llround(f * .6), 1}}); }},
        {"underline", QT_TRANSLATE_NOOP("Style", "Underline"), [](Clip &c, double f) { Shape s; s.kind = ShapeKind::Free; s.closed = false; s.w = .8; s.h = .035; s.fill = ShapeFill::None; s.stroke = .014; s.strokeColour = orange; s.points = {{-1, .4}, {-.4, -.7}, {.1, .2}, {1, -.6}}; c.shape.set(s); c.y = .1; key(c, "sTo", {{0, 0}, {std::llround(f * .7), 1}}); }},
        {"line", QT_TRANSLATE_NOOP("Style", "Line"), [](Clip &c, double) { c.shape.set(line(.8, .012, Qt::white)); }},
        {"ants", QT_TRANSLATE_NOOP("Style", "Moving dashes"), [](Clip &c, double f) { Shape s; s.w = .8; s.h = .45; s.fill = ShapeFill::None; s.stroke = .01; s.dash = 3; c.shape.set(s); const auto n = std::max<int64_t>(c.length, 1); key(c, "sShift", {{0, 0, Ease::Linear}, {n, double(n) / f * .06, Ease::Linear}}); }},
        {"radar", QT_TRANSLATE_NOOP("Style", "Growing ring"), [](Clip &c, double f) { Shape s; s.kind = ShapeKind::Ellipse; s.fill = ShapeFill::None; s.stroke = .03; s.strokeColour = cyan; c.shape.set(s); const auto n = std::llround(f); key(c, "scale", {{0, .05}, {n, 1.6}}); key(c, "opacity", {{0, 1}, {n / 3, 1}, {n, 0}}); }}};
    return v;
}

} // namespace omc
