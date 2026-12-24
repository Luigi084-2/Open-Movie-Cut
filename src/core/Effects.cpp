// SPDX-License-Identifier: GPL-3.0-or-later
#include "Effects.h"
#include <QCoreApplication>
#include <QHash>
#include <QJsonArray>
#include <algorithm>
#include <cmath>

namespace omc {

TrackPoint Motion::at(double s) const
{
    if (points.empty()) return {0.5, 0.5, 0.2, 0.2, 0};
    const double f = std::clamp(s * fps - double(first), 0.0, double(points.size() - 1));
    const size_t i = size_t(f), j = std::min(i + 1, points.size() - 1);
    const double t = f - double(i);
    const auto &a = points[i], &b = points[j];
    auto m = [t](double u, double v) { return u + (v - u) * t; };
    return {m(a.x, b.x), m(a.y, b.y), m(a.w, b.w), m(a.h, b.h), m(a.rotation, b.rotation)};
}

bool Motion::visible(double s) const
{
    const double f = s * fps - double(first);
    return !(outBefore && f < -0.5) && !(outAfter && f > double(points.size()) - 0.5);
}

static double num(const QJsonObject &o, const char *k, double def, double lo, double hi) { return std::clamp(o[k].toDouble(def), lo, hi); }
static QJsonArray arr(const Rgb &v) { return {v[0], v[1], v[2]}; }
static Rgb rgb(const QJsonObject &o, const char *k, double def, double lo, double hi)
{
    const auto a = o[k].toArray();
    Rgb r;
    for (int i = 0; i < 3; ++i) r[size_t(i)] = std::clamp(a.at(i).toDouble(def), lo, hi);
    return r;
}

QJsonObject toJson(const Grade &g)
{
    QJsonObject o{{"exposure", g.exposure}, {"contrast", g.contrast}, {"highlights", g.highlights}, {"shadows", g.shadows}, {"whites", g.whites}, {"blacks", g.blacks},
        {"temperature", g.temperature}, {"tint", g.tint}, {"saturation", g.saturation}, {"vibrance", g.vibrance}, {"hue", g.hue}, {"lift", arr(g.lift)}, {"gamma", arr(g.gamma)},
        {"gain", arr(g.gain)}, {"vignette", g.vignette}, {"sharpen", g.sharpen}, {"grain", g.grain}, {"denoise", g.denoise}, {"lutMix", g.lutMix}};
    if (!g.lut.isEmpty()) o["lut"] = g.lut;
    return o;
}

std::vector<QPointF> outlineOf(const std::vector<QPointF> &points, bool curved, int most)
{
    const size_t n = points.size();
    if (!curved || n < 3) return points;
    std::vector<QPointF> o;
    const int steps = std::max(1, most / int(n));
    for (size_t i = 0; i < n; ++i) { // Catmull-Rom: through every point
        const QPointF a = points[(i + n - 1) % n], b = points[i], c = points[(i + 1) % n], d = points[(i + 2) % n];
        for (int k = 0; k < steps; ++k) {
            const double t = double(k) / steps, t2 = t * t, t3 = t2 * t;
            o.push_back(0.5 * (2 * b + (c - a) * t + (2 * a - 5 * b + 4 * c - d) * t2 + (3 * b - a - 3 * c + d) * t3));
        }
    }
    return o;
}
std::vector<QPointF> Mask::outline() const { return outlineOf(points, curved, 64); }

static QJsonArray toJson(const std::vector<QPointF> &points)
{
    QJsonArray a;
    for (auto &q : points) { a.append(q.x()); a.append(q.y()); }
    return a;
}
static std::vector<QPointF> pointsFromJson(const QJsonArray &a)
{
    std::vector<QPointF> pts;
    for (int i = 0; i + 1 < a.size() && int(pts.size()) < kMaskPoints; i += 2) pts.push_back({std::clamp(a[i].toDouble(), -100.0, 100.0), std::clamp(a[i + 1].toDouble(), -100.0, 100.0)});
    return pts;
}

QJsonObject toJson(const Mask &m)
{
    return {{"points", toJson(m.points)}, {"curved", m.curved}, {"shape", int(m.shape)}, {"x", m.x}, {"y", m.y}, {"w", m.w}, {"h", m.h}, {"rotation", m.rotation}, {"feather", m.feather},
            {"invert", m.invert}, {"colourOnly", m.colourOnly}, {"follow", m.followId}};
}
Mask maskFromJson(const QJsonObject &o)
{
    const auto pts = pointsFromJson(o["points"].toArray());
    return {MaskShape(std::clamp(o["shape"].toInt(), 0, pts.size() > 2 ? 3 : 2)), num(o, "x", .5, -5, 5), num(o, "y", .5, -5, 5), num(o, "w", .5, .002, 10), num(o, "h", .5, .002, 10),
            num(o, "rotation", 0, -3600, 3600), num(o, "feather", .15, 0, 2), o["invert"].toBool(), o["colourOnly"].toBool(true), o["follow"].toString(), pts, o["curved"].toBool(true)};
}

QJsonObject toJson(const Key &k) { return {{"on", k.on}, {"colour", k.colour}, {"tolerance", k.tolerance}, {"softness", k.softness}, {"spill", k.spill}, {"mode", k.mode}, {"choke", k.choke}, {"edge", k.edge}, {"black", k.black}, {"white", k.white}, {"show", k.show}}; }
Key keyFromJson(const QJsonObject &o)
{
    Key k;
    k.on = o["on"].toBool(); k.colour = o["colour"].toInt(k.colour) & 0xffffff;
    k.tolerance = std::clamp(o["tolerance"].toDouble(k.tolerance), 0.0, 1.0); k.softness = std::clamp(o["softness"].toDouble(k.softness), 0.0, 1.0);
    k.spill = std::clamp(o["spill"].toDouble(k.spill), 0.0, 1.0);
    k.mode = std::clamp(o["mode"].toInt(), 0, 2); k.choke = std::clamp(o["choke"].toDouble(), -1.0, 1.0); k.edge = std::clamp(o["edge"].toDouble(), 0.0, 1.0);
    k.black = std::clamp(o["black"].toDouble(), 0.0, 0.95); k.white = std::clamp(o["white"].toDouble(1), k.black + 0.02, 1.0); k.show = o["show"].toBool();
    return k;
}

Grade gradeFromJson(const QJsonObject &o)
{
    Grade g;
    g.exposure = num(o, "exposure", 0, -6, 6); g.contrast = num(o, "contrast", 0, -1, 1);
    g.highlights = num(o, "highlights", 0, -1, 1); g.shadows = num(o, "shadows", 0, -1, 1); g.whites = num(o, "whites", 0, -1, 1); g.blacks = num(o, "blacks", 0, -1, 1);
    g.temperature = num(o, "temperature", 0, -1, 1); g.tint = num(o, "tint", 0, -1, 1);
    g.saturation = num(o, "saturation", 1, 0, 4); g.vibrance = num(o, "vibrance", 0, -1, 1); g.hue = num(o, "hue", 0, -180, 180);
    g.lift = rgb(o, "lift", 0, -1, 1); g.gamma = rgb(o, "gamma", 1, 0.1, 8); g.gain = rgb(o, "gain", 1, 0, 4);
    g.vignette = num(o, "vignette", 0, -1, 1); g.sharpen = num(o, "sharpen", 0, -1, 1); g.grain = num(o, "grain", 0, 0, 1); g.denoise = num(o, "denoise", 0, 0, 1);
    g.lut = o["lut"].toString(); g.lutMix = num(o, "lutMix", 1, 0, 1);
    return g;
}

QJsonObject toJson(const Sound &s)
{
    return {{"eq", QJsonArray{s.eq[0], s.eq[1], s.eq[2], s.eq[3], s.eq[4]}}, {"lowCut", s.lowCut}, {"highCut", s.highCut}, {"gate", s.gate}, {"threshold", s.threshold},
            {"ratio", s.ratio}, {"makeup", s.makeup}, {"reverb", s.reverb}, {"pan", s.pan}, {"gain", s.gain}};
}

Sound soundFromJson(const QJsonObject &o)
{
    Sound s;
    const auto e = o["eq"].toArray();
    for (int i = 0; i < 5; ++i) s.eq[size_t(i)] = std::clamp(e.at(i).toDouble(), -24.0, 24.0);
    s.lowCut = num(o, "lowCut", 0, 0, 2000); s.highCut = num(o, "highCut", 0, 0, 40000); s.gate = num(o, "gate", -90, -90, 0);
    s.threshold = num(o, "threshold", 0, -60, 0); s.ratio = num(o, "ratio", 3, 1, 20); s.makeup = num(o, "makeup", 0, 0, 30);
    s.reverb = num(o, "reverb", 0, 0, 1); s.pan = num(o, "pan", 0, -1, 1); s.gain = num(o, "gain", 0, -60, 40);
    return s;
}

QJsonObject toJson(const Tracker &t)
{
    QJsonArray a;
    if (t.motion) for (auto &p : t.motion->points) for (double v : {p.x, p.y, p.w, p.h, p.rotation}) a.append(v);
    return {{"id", t.id}, {"name", t.name}, {"hide", int(t.hide)}, {"amount", t.amount}, {"grow", t.grow}, {"shape", int(t.shape)}, {"outline", toJson(t.points)}, {"curved", t.curved},
            {"outBefore", t.motion && t.motion->outBefore}, {"outAfter", t.motion && t.motion->outAfter},
            {"fps", t.motion ? t.motion->fps : 25}, {"first", double(t.motion ? t.motion->first : 0)}, {"points", a}};
}

Tracker trackerFromJson(const QJsonObject &o)
{
    Tracker t{o["id"].toString(), o["name"].toString(), {}, Hide(std::clamp(o["hide"].toInt(), 0, 3)), num(o, "amount", .5, 0, 1), num(o, "grow", 1.15, .2, 5)};
    t.points = pointsFromJson(o["outline"].toArray()); t.curved = o["curved"].toBool(true);
    t.shape = MaskShape(std::clamp(o["shape"].toInt(o["ellipse"].toBool() ? 2 : 1), 1, t.points.size() > 2 ? 3 : 2)); // "ellipse": before 0.5.2
    auto m = std::make_shared<Motion>();
    m->fps = num(o, "fps", 25, 1, 1000);
    m->first = int64_t(o["first"].toDouble()); m->outBefore = o["outBefore"].toBool(); m->outAfter = o["outAfter"].toBool();
    const auto a = o["points"].toArray();
    for (int i = 0; i + 4 < a.size(); i += 5)
        m->points.push_back({a[i].toDouble(), a[i + 1].toDouble(), a[i + 2].toDouble(), a[i + 3].toDouble(), a[i + 4].toDouble()});
    t.motion = m;
    return t;
}


const std::vector<TransitionDef> &transitionDefs()
{
    static const char *fade = QT_TRANSLATE_NOOP("Effects", "Fades"), *wipe = QT_TRANSLATE_NOOP("Effects", "Wipes"), *shape = QT_TRANSLATE_NOOP("Effects", "Shapes"), *move = QT_TRANSLATE_NOOP("Effects", "Movements"), *zoom = QT_TRANSLATE_NOOP("Effects", "Zooms and rotations"), *three = QT_TRANSLATE_NOOP("Effects", "3D"), *light = QT_TRANSLATE_NOOP("Effects", "Light and glitch"), *art = QT_TRANSLATE_NOOP("Effects", "Artistic");
    static const std::vector<TransitionDef> t = {
        {"dissolve", QT_TRANSLATE_NOOP("Effects", "Cross dissolve"), fade, 0, 0, 0}, {"fade-black", QT_TRANSLATE_NOOP("Effects", "Fade through black"), fade, 1, 0, 0}, {"fade-white", QT_TRANSLATE_NOOP("Effects", "Fade through white"), fade, 1, 1, 0},
        {"additive", QT_TRANSLATE_NOOP("Effects", "Additive dissolve"), fade, 2, 0, 0}, {"blur", QT_TRANSLATE_NOOP("Effects", "Blur dissolve"), fade, 22, 0, 0}, {"luma-dark", QT_TRANSLATE_NOOP("Effects", "Dark areas first"), fade, 3, 0, 0}, {"luma-light", QT_TRANSLATE_NOOP("Effects", "Bright areas first"), fade, 3, 1, 0},
        {"wipe-left", QT_TRANSLATE_NOOP("Effects", "Wipe left"), wipe, 4, -1, 0}, {"wipe-right", QT_TRANSLATE_NOOP("Effects", "Wipe right"), wipe, 4, 1, 0}, {"wipe-up", QT_TRANSLATE_NOOP("Effects", "Wipe up"), wipe, 4, 0, -1}, {"wipe-down", QT_TRANSLATE_NOOP("Effects", "Wipe down"), wipe, 4, 0, 1},
        {"wipe-diagonal", QT_TRANSLATE_NOOP("Effects", "Diagonal wipe"), wipe, 4, 1, 1}, {"wipe-diagonal2", QT_TRANSLATE_NOOP("Effects", "Reverse diagonal wipe"), wipe, 4, -1, 1},
        {"soft-left", QT_TRANSLATE_NOOP("Effects", "Soft wipe left"), wipe, 5, -1, 0}, {"soft-right", QT_TRANSLATE_NOOP("Effects", "Soft wipe right"), wipe, 5, 1, 0}, {"soft-down", QT_TRANSLATE_NOOP("Effects", "Soft wipe down"), wipe, 5, 0, 1}, {"soft-diagonal", QT_TRANSLATE_NOOP("Effects", "Soft diagonal wipe"), wipe, 5, 1, 1},
        {"barn-open", QT_TRANSLATE_NOOP("Effects", "Curtains open"), wipe, 6, 1, 0}, {"barn-close", QT_TRANSLATE_NOOP("Effects", "Curtains close"), wipe, 7, 1, 0}, {"barn-open-v", QT_TRANSLATE_NOOP("Effects", "Letterbox open"), wipe, 6, 0, 1}, {"barn-close-v", QT_TRANSLATE_NOOP("Effects", "Letterbox close"), wipe, 7, 0, 1},
        {"clock", QT_TRANSLATE_NOOP("Effects", "Clock"), wipe, 9, 1, 1}, {"clock-back", QT_TRANSLATE_NOOP("Effects", "Counter-clock"), wipe, 9, -1, 1}, {"clock-double", QT_TRANSLATE_NOOP("Effects", "Two hands"), wipe, 9, 1, 2}, {"windmill", QT_TRANSLATE_NOOP("Effects", "Windmill"), wipe, 9, 1, 6},
        {"blinds-h", QT_TRANSLATE_NOOP("Effects", "Horizontal blinds"), wipe, 10, 0, 1}, {"blinds-v", QT_TRANSLATE_NOOP("Effects", "Vertical blinds"), wipe, 10, 1, 0}, {"stripes", QT_TRANSLATE_NOOP("Effects", "Diagonal stripes"), wipe, 10, 0.7, 0.7},
        {"circle", QT_TRANSLATE_NOOP("Effects", "Circle opens"), shape, 8, 0, 0}, {"circle-close", QT_TRANSLATE_NOOP("Effects", "Circle closes"), shape, 8, 0, 1}, {"diamond", QT_TRANSLATE_NOOP("Effects", "Diamond"), shape, 8, 1, 0}, {"rectangle", QT_TRANSLATE_NOOP("Effects", "Rectangle"), shape, 8, 2, 0},
        {"star", QT_TRANSLATE_NOOP("Effects", "Star"), shape, 8, 3, 0}, {"heart", QT_TRANSLATE_NOOP("Effects", "Heart"), shape, 8, 4, 0}, {"heart-close", QT_TRANSLATE_NOOP("Effects", "Heart closes"), shape, 8, 4, 1}, {"hexagon", QT_TRANSLATE_NOOP("Effects", "Hexagon"), shape, 8, 5, 0},
        {"checker", QT_TRANSLATE_NOOP("Effects", "Checkerboard"), shape, 11, 0, 0}, {"blocks", QT_TRANSLATE_NOOP("Effects", "Random blocks"), shape, 12, 9, 0}, {"pixels", QT_TRANSLATE_NOOP("Effects", "Pixel dust"), shape, 12, 60, 0}, {"honeycomb", QT_TRANSLATE_NOOP("Effects", "Honeycomb"), shape, 38, 0, 0}, {"dots", QT_TRANSLATE_NOOP("Effects", "Dots"), shape, 41, 0, 0},
        {"spiral", QT_TRANSLATE_NOOP("Effects", "Spiral"), shape, 45, 0, 0}, {"spiral-in", QT_TRANSLATE_NOOP("Effects", "Inward spiral"), shape, 45, 1, 0},
        {"slide-left", QT_TRANSLATE_NOOP("Effects", "Slide left"), move, 13, -1, 0}, {"slide-right", QT_TRANSLATE_NOOP("Effects", "Slide right"), move, 13, 1, 0}, {"slide-up", QT_TRANSLATE_NOOP("Effects", "Slide up"), move, 13, 0, -1}, {"slide-down", QT_TRANSLATE_NOOP("Effects", "Slide down"), move, 13, 0, 1},
        {"push-left", QT_TRANSLATE_NOOP("Effects", "Push left"), move, 14, -1, 0}, {"push-right", QT_TRANSLATE_NOOP("Effects", "Push right"), move, 14, 1, 0}, {"push-up", QT_TRANSLATE_NOOP("Effects", "Push up"), move, 14, 0, -1}, {"push-down", QT_TRANSLATE_NOOP("Effects", "Push down"), move, 14, 0, 1},
        {"reveal-left", QT_TRANSLATE_NOOP("Effects", "Reveal left"), move, 15, -1, 0}, {"reveal-right", QT_TRANSLATE_NOOP("Effects", "Reveal right"), move, 15, 1, 0}, {"split-h", QT_TRANSLATE_NOOP("Effects", "Split sideways"), move, 16, 1, 0}, {"split-v", QT_TRANSLATE_NOOP("Effects", "Split up and down"), move, 16, 0, 1},
        {"strips-h", QT_TRANSLATE_NOOP("Effects", "Sliding strips"), move, 39, 1, 0}, {"strips-v", QT_TRANSLATE_NOOP("Effects", "Falling strips"), move, 39, 0, 1}, {"squeeze-h", QT_TRANSLATE_NOOP("Effects", "Squeeze sideways"), move, 36, 1, 0}, {"squeeze-v", QT_TRANSLATE_NOOP("Effects", "Squeeze down"), move, 36, 0, 1},
        {"bounce", QT_TRANSLATE_NOOP("Effects", "Bounce"), move, 40, 0, 1}, {"whip-left", QT_TRANSLATE_NOOP("Effects", "Whip pan left"), move, 21, -1, 0}, {"whip-right", QT_TRANSLATE_NOOP("Effects", "Whip pan right"), move, 21, 1, 0}, {"whip-up", QT_TRANSLATE_NOOP("Effects", "Whip pan up"), move, 21, 0, -1}, {"whip-down", QT_TRANSLATE_NOOP("Effects", "Whip pan down"), move, 21, 0, 1},
        {"film-roll", QT_TRANSLATE_NOOP("Effects", "Film roll"), move, 44, 0, 0},
        {"zoom-in", QT_TRANSLATE_NOOP("Effects", "Zoom in"), zoom, 17, 0, 0}, {"zoom-out", QT_TRANSLATE_NOOP("Effects", "Zoom out"), zoom, 18, 0, 0}, {"zoom-blur", QT_TRANSLATE_NOOP("Effects", "Blurred zoom"), zoom, 19, 0, 0}, {"fly", QT_TRANSLATE_NOOP("Effects", "Fly through"), zoom, 42, 0, 0},
        {"spin", QT_TRANSLATE_NOOP("Effects", "Spin"), zoom, 20, 1, 0}, {"spin-back", QT_TRANSLATE_NOOP("Effects", "Spin back"), zoom, 20, -1, 0}, {"swirl", QT_TRANSLATE_NOOP("Effects", "Swirl"), zoom, 29, 1, 0},
        {"cube-left", QT_TRANSLATE_NOOP("Effects", "Cube left"), three, 32, 1, 0}, {"cube-right", QT_TRANSLATE_NOOP("Effects", "Cube right"), three, 32, -1, 0}, {"cube-up", QT_TRANSLATE_NOOP("Effects", "Cube up"), three, 32, 0, 1}, {"flip-h", QT_TRANSLATE_NOOP("Effects", "Card flip"), three, 33, 1, 0}, {"flip-v", QT_TRANSLATE_NOOP("Effects", "Vertical card flip"), three, 33, 0, 1},
        {"page", QT_TRANSLATE_NOOP("Effects", "Page turn"), three, 34, -1, 0}, {"page-corner", QT_TRANSLATE_NOOP("Effects", "Page corner"), three, 34, -0.7, -0.5},
        {"flash", QT_TRANSLATE_NOOP("Effects", "Flash"), light, 27, 0, 0}, {"light-leak", QT_TRANSLATE_NOOP("Effects", "Light leak"), light, 26, 0, 0}, {"glitch", QT_TRANSLATE_NOOP("Effects", "Glitch"), light, 24, 0, 0}, {"rgb-split", QT_TRANSLATE_NOOP("Effects", "RGB split"), light, 25, 0, 0}, {"tv-off", QT_TRANSLATE_NOOP("Effects", "Old television"), light, 35, 0, 0}, {"shake", QT_TRANSLATE_NOOP("Effects", "Shake"), light, 43, 0, 0},
        {"ink", QT_TRANSLATE_NOOP("Effects", "Ink"), art, 31, 0, 0}, {"burn", QT_TRANSLATE_NOOP("Effects", "Burning paper"), art, 31, 1, 0}, {"ripple", QT_TRANSLATE_NOOP("Effects", "Ripple"), art, 28, 0, 0}, {"waves", QT_TRANSLATE_NOOP("Effects", "Waves"), art, 30, 0, 0}, {"mosaic", QT_TRANSLATE_NOOP("Effects", "Mosaic"), art, 23, 0, 0}, {"kaleidoscope", QT_TRANSLATE_NOOP("Effects", "Kaleidoscope"), art, 37, 0, 0},
    };
    return t;
}

const TransitionDef *findTransition(const QString &id)
{
    static const auto map = [] { QHash<QString, const TransitionDef *> m; for (auto &d : transitionDefs()) m.insert(d.id, &d); return m; }();
    return map.value(id, nullptr);
}

QString effectText(const char *s) { return QCoreApplication::translate("Effects", s); }
QString transitionName(const QString &id) { const auto *d = findTransition(id); return d ? effectText(d->name) : id; }

const std::vector<Look> &looks()
{
    static const auto make = [](auto fn) { Grade g; fn(g); return g; };
#define L(id, name, ...) {id, name, make([](Grade &g) { __VA_ARGS__; })}
    static const std::vector<Look> l = {
        L("natural", QT_TRANSLATE_NOOP("Effects", "Natural"), (void)g),
        L("vivid", QT_TRANSLATE_NOOP("Effects", "Vivid"), g.contrast = .15; g.vibrance = .5; g.saturation = 1.12; g.blacks = -.1),
        L("cinema", QT_TRANSLATE_NOOP("Effects", "Cinema teal and orange"), g.contrast = .18; g.lift = {-.03, .01, .045}; g.gain = {1.08, 1.0, .9}; g.vibrance = .25; g.vignette = .25),
        L("blockbuster", QT_TRANSLATE_NOOP("Effects", "Blockbuster"), g.contrast = .3; g.lift = {-.05, .015, .06}; g.gain = {1.12, 1.0, .86}; g.saturation = 1.1; g.sharpen = .2; g.vignette = .35),
        L("golden", QT_TRANSLATE_NOOP("Effects", "Golden hour"), g.temperature = .4; g.exposure = .15; g.highlights = -.2; g.shadows = .15; g.vibrance = .3; g.gain = {1.04, 1.0, .94}),
        L("warm", QT_TRANSLATE_NOOP("Effects", "Warm"), g.temperature = .25; g.vibrance = .1),
        L("cold", QT_TRANSLATE_NOOP("Effects", "Cold"), g.temperature = -.28; g.tint = -.05),
        L("night", QT_TRANSLATE_NOOP("Effects", "Day for night"), g.exposure = -1.3; g.temperature = -.5; g.saturation = .55; g.contrast = .15; g.vignette = .5),
        L("bw", QT_TRANSLATE_NOOP("Effects", "Black and white"), g.saturation = 0; g.contrast = .12),
        L("noir", QT_TRANSLATE_NOOP("Effects", "Film noir"), g.saturation = 0; g.contrast = .5; g.blacks = -.35; g.vignette = .55; g.grain = .25),
        L("sepia", QT_TRANSLATE_NOOP("Effects", "Sepia"), g.saturation = 0; g.gain = {1.1, .98, .78}; g.lift = {.05, .02, -.02}; g.vignette = .3),
        L("vintage", QT_TRANSLATE_NOOP("Effects", "Vintage"), g.contrast = -.12; g.lift = {.07, .035, .06}; g.gain = {1.02, .98, .86}; g.saturation = .78; g.grain = .3; g.vignette = .3),
        L("seventies", QT_TRANSLATE_NOOP("Effects", "Seventies film"), g.temperature = .22; g.lift = {.06, .03, -.01}; g.gamma = {1.06, 1.0, .92}; g.saturation = .9; g.grain = .4; g.contrast = .05),
        L("matte", QT_TRANSLATE_NOOP("Effects", "Faded matte"), g.blacks = .5; g.contrast = -.1; g.saturation = .85; g.highlights = -.2),
        L("pastel", QT_TRANSLATE_NOOP("Effects", "Pastel"), g.exposure = .3; g.contrast = -.25; g.saturation = .75; g.shadows = .35; g.lift = {.05, .03, .06}),
        L("bleach", QT_TRANSLATE_NOOP("Effects", "Bleach bypass"), g.saturation = .4; g.contrast = .4; g.highlights = .15; g.sharpen = .3),
        L("cyberpunk", QT_TRANSLATE_NOOP("Effects", "Cyberpunk"), g.lift = {.03, -.03, .13}; g.gain = {1.1, .92, 1.15}; g.contrast = .25; g.saturation = 1.35; g.vignette = .3),
        L("forest", QT_TRANSLATE_NOOP("Effects", "Forest"), g.tint = -.25; g.temperature = -.05; g.saturation = 1.05; g.contrast = .1; g.lift = {-.01, .02, 0}),
        L("hdr", QT_TRANSLATE_NOOP("Effects", "Soft HDR"), g.shadows = .5; g.highlights = -.5; g.vibrance = .35; g.contrast = .1; g.sharpen = .25),
        L("dream", QT_TRANSLATE_NOOP("Effects", "Dream"), g.exposure = .25; g.sharpen = -.7; g.highlights = .25; g.saturation = 1.1; g.vignette = -.25),
    };
#undef L
    return l;
}

const std::vector<SoundPreset> &soundPresets()
{
    static const auto make = [](auto fn) { Sound s; fn(s); return s; };
#define S(id, name, ...) {id, name, make([](Sound &s) { __VA_ARGS__; })}
    static const std::vector<SoundPreset> l = {
        S("flat", QT_TRANSLATE_NOOP("Effects", "Untouched"), (void)s),
        S("voice", QT_TRANSLATE_NOOP("Effects", "Clear voice"), s.lowCut = 90; s.eq = {-2, -2.5, 0, 3, 1.5}; s.threshold = -22; s.ratio = 3; s.makeup = 5),
        S("radio", QT_TRANSLATE_NOOP("Effects", "Radio voice"), s.lowCut = 80; s.eq = {3, 1, -1, 3.5, 2}; s.threshold = -30; s.ratio = 5; s.makeup = 9; s.gate = -52),
        S("interview", QT_TRANSLATE_NOOP("Effects", "Interview outdoors"), s.lowCut = 140; s.eq = {-6, -2, 1, 3, 0}; s.threshold = -24; s.ratio = 4; s.makeup = 6; s.gate = -46),
        S("music", QT_TRANSLATE_NOOP("Effects", "Music, more punch"), s.eq = {2.5, 0, -.5, 1, 2}; s.threshold = -14; s.ratio = 2; s.makeup = 2),
        S("bass", QT_TRANSLATE_NOOP("Effects", "Deep bass"), s.eq = {7, 3, 0, 0, 0}),
        S("bright", QT_TRANSLATE_NOOP("Effects", "Bright"), s.eq = {0, -1, 0, 2.5, 4.5}),
        S("warm", QT_TRANSLATE_NOOP("Effects", "Warm sound"), s.eq = {2, 2.5, 0, -1.5, -2.5}),
        S("wind", QT_TRANSLATE_NOOP("Effects", "Less wind and rumble"), s.lowCut = 180; s.eq = {-12, -3, 0, 0, 0}),
        S("phone", QT_TRANSLATE_NOOP("Effects", "Telephone"), s.lowCut = 400; s.highCut = 3200; s.eq = {0, 0, 5, 2, 0}; s.threshold = -25; s.ratio = 6; s.makeup = 5),
        S("tannoy", QT_TRANSLATE_NOOP("Effects", "Loudspeaker"), s.lowCut = 500; s.highCut = 5000; s.eq = {0, 0, 7, 0, 0}; s.reverb = .35),
        S("room", QT_TRANSLATE_NOOP("Effects", "Room"), s.reverb = .2), S("hall", QT_TRANSLATE_NOOP("Effects", "Concert hall"), s.reverb = .5), S("cathedral", QT_TRANSLATE_NOOP("Effects", "Cathedral"), s.reverb = .85),
        S("muffled", QT_TRANSLATE_NOOP("Effects", "Behind a door"), s.highCut = 700; s.eq = {3, 1, 0, 0, 0}),
    };
#undef S
    return l;
}

QJsonObject toJson(const Fx &f) { return {{"blur", f.blur}, {"glow", f.glow}, {"aberration", f.aberration}, {"pixels", f.pixels}, {"glitch", f.glitch}, {"wave", f.wave}}; }
Fx fxFromJson(const QJsonObject &o)
{
    return {num(o, "blur", 0, 0, 1), num(o, "glow", 0, 0, 1), num(o, "aberration", 0, 0, 1), num(o, "pixels", 0, 0, 1), num(o, "glitch", 0, 0, 1), num(o, "wave", 0, 0, 1)};
}

const std::vector<FxPreset> &fxPresets()
{
    static const std::vector<FxPreset> t = {
        {"blur", QT_TRANSLATE_NOOP("Effects", "Blur"), {.blur = .35}},
        {"glow", QT_TRANSLATE_NOOP("Effects", "Glow"), {.glow = .5}},
        {"dream", QT_TRANSLATE_NOOP("Effects", "Dream"), {.blur = .06, .glow = .85}},
        {"fringes", QT_TRANSLATE_NOOP("Effects", "Colour fringes"), {.aberration = .4}},
        {"glitch", QT_TRANSLATE_NOOP("Effects", "Glitch"), {.aberration = .25, .glitch = .5}},
        {"pixels", QT_TRANSLATE_NOOP("Effects", "Pixels"), {.pixels = .35}},
        {"water", QT_TRANSLATE_NOOP("Effects", "Under water"), {.blur = .04, .wave = .45}},
        {"tape", QT_TRANSLATE_NOOP("Effects", "Old tape"), {.blur = .05, .aberration = .35, .glitch = .15}},
    };
    return t;
}

const std::vector<ParticlePreset> &particlePresets()
{
    static const auto make = [](auto fn) { Particles p; fn(p); return p; };
#define K(id, name, x, y, ...) {id, name, make([](Particles &p) { p.preset = id; __VA_ARGS__; }), x, y}
    static const std::vector<ParticlePreset> t = {
        K("snow", QT_TRANSLATE_NOOP("Effects", "Snow"), 0, -.56, p.sprite = Sprite::Flake; p.w = 1.3; p.rate = 90; p.life = 9; p.size = .018; p.sizeVar = .6; p.speed = .15; p.angle = 270; p.spread = 20; p.wind = .03; p.turbulence = .12; p.spin = 40; p.fadeIn = 0; p.fadeOut = .05; p.warm = true),
        K("rain", QT_TRANSLATE_NOOP("Effects", "Rain"), 0, -.6, p.w = 1.4; p.rate = 700; p.life = 1; p.lifeVar = .1; p.size = .0035; p.sizeVar = .3; p.speed = 1.6; p.speedVar = .2; p.angle = 265; p.spread = 2; p.opacity = .55; p.streak = .035; p.fadeIn = 0; p.fadeOut = 0; p.colours = {0xcfe0f0, 0xcfe0f0, 0xcfe0f0}; p.warm = true),
        K("fire", QT_TRANSLATE_NOOP("Effects", "Fire"), 0, .3, p.sprite = Sprite::Smoke; p.w = .07; p.h = .02; p.rate = 90; p.life = 1; p.size = .15; p.sizeEnd = .3; p.speed = .5; p.spread = 14; p.turbulence = .06; p.spin = 90; p.opacity = .3; p.fadeIn = .25; p.fadeOut = .6; p.additive = 1; p.colours = {0xffd27a, 0xff7a1c, 0xb01806}),
        K("smoke", QT_TRANSLATE_NOOP("Effects", "Smoke"), 0, .3, p.sprite = Sprite::Smoke; p.w = .03; p.rate = 22; p.life = 5; p.size = .11; p.sizeEnd = 4; p.speed = .32; p.spread = 16; p.wind = .05; p.drag = .3; p.turbulence = .05; p.spin = 25; p.opacity = .28; p.fadeIn = .15; p.fadeOut = .7; p.colours = {0x8a8a8e, 0x9c9ca0, 0xb4b4b8}),
        K("sparks", QT_TRANSLATE_NOOP("Effects", "Sparks"), 0, .1, p.rate = 220; p.life = 1; p.lifeVar = .5; p.size = .0095; p.sizeEnd = .4; p.speed = .9; p.speedVar = .6; p.spread = 110; p.gravity = 1.3; p.drag = .8; p.streak = .03; p.additive = 1; p.fadeIn = 0; p.fadeOut = .5; p.colours = {0xfff3c8, 0xffb13a, 0xff4a0a}),
        K("embers", QT_TRANSLATE_NOOP("Effects", "Embers"), 0, .55, p.w = 1.1; p.rate = 34; p.life = 5; p.size = .012; p.speed = .16; p.spread = 50; p.turbulence = .16; p.additive = 1; p.fadeOut = .5; p.colours = {0xffd08a, 0xff8a2a, 0xe03010}; p.warm = true),
        K("fireworks", QT_TRANSLATE_NOOP("Effects", "Fireworks"), 0, -.18, p.w = .7; p.h = .3; p.rate = 160; p.every = .9; p.life = 1.7; p.lifeVar = .25; p.size = .014; p.sizeEnd = .5; p.speed = .75; p.speedVar = .25; p.spread = 360; p.gravity = .28; p.drag = 1.9; p.streak = .035; p.additive = 1; p.fadeIn = 0; p.fadeOut = .6; p.colours = {0xffffff, 0xff5a4a, 0xff2a5a}; p.colourVar = 1),
        K("confetti", QT_TRANSLATE_NOOP("Effects", "Confetti"), 0, -.56, p.sprite = Sprite::Square; p.w = 1.1; p.rate = 110; p.life = 5; p.lifeVar = .1; p.size = .02; p.sizeVar = .35; p.speed = .25; p.angle = 270; p.spread = 40; p.gravity = .06; p.turbulence = .08; p.spin = 260; p.fadeIn = 0; p.fadeOut = .05; p.colours = {0xff3b5c, 0xff3b5c, 0xff3b5c}; p.colourVar = 1),
        K("burst", QT_TRANSLATE_NOOP("Effects", "Confetti cannon"), 0, .5, p.sprite = Sprite::Square; p.w = .02; p.rate = 260; p.every = 60; p.life = 5; p.lifeVar = .2; p.size = .02; p.sizeVar = .35; p.speed = 2; p.speedVar = .6; p.spread = 75; p.gravity = .75; p.drag = 1.6; p.turbulence = .06; p.spin = 300; p.fadeIn = 0; p.fadeOut = .1; p.colours = {0xff3b5c, 0xff3b5c, 0xff3b5c}; p.colourVar = 1),
        K("dust", QT_TRANSLATE_NOOP("Effects", "Floating dust"), 0, 0, p.w = 1.1; p.h = 1.1; p.rate = 30; p.life = 7; p.size = .01; p.sizeVar = .8; p.speed = .02; p.spread = 360; p.turbulence = .1; p.opacity = .6; p.additive = 1; p.fadeIn = .3; p.fadeOut = .4; p.colours = {0xffe9c4, 0xffe9c4, 0xffe9c4}; p.warm = true),
        K("bokeh", QT_TRANSLATE_NOOP("Effects", "Lights out of focus"), 0, 0, p.sprite = Sprite::Disc; p.w = 1.1; p.h = 1.1; p.rate = 6; p.life = 6; p.size = .13; p.sizeVar = .6; p.speed = .03; p.spread = 360; p.opacity = .35; p.additive = 1; p.fadeIn = .35; p.fadeOut = .4; p.colours = {0xffb066, 0xff8a5a, 0xff6a8a}; p.colourVar = .18; p.warm = true),
        K("magic", QT_TRANSLATE_NOOP("Effects", "Magic dust"), 0, 0, p.sprite = Sprite::Star; p.w = .03; p.h = .05; p.rate = 90; p.life = 1.4; p.size = .026; p.sizeVar = .7; p.sizeEnd = .2; p.speed = .12; p.spread = 360; p.gravity = .12; p.turbulence = .04; p.spin = 60; p.additive = 1; p.fadeIn = .1; p.fadeOut = .5; p.colours = {0xffffff, 0xffe27a, 0x7ad0ff}; p.colourVar = .1),
        K("bubbles", QT_TRANSLATE_NOOP("Effects", "Bubbles"), 0, .55, p.sprite = Sprite::Bubble; p.w = 1; p.rate = 9; p.life = 7; p.size = .05; p.sizeVar = .7; p.speed = .18; p.spread = 14; p.turbulence = .1; p.opacity = .85; p.fadeIn = .03; p.fadeOut = .03; p.colours = {0xd8f4ff, 0xd8f4ff, 0xd8f4ff}; p.warm = true),
        K("leaves", QT_TRANSLATE_NOOP("Effects", "Autumn leaves"), 0, -.58, p.sprite = Sprite::Leaf; p.w = 1.3; p.rate = 7; p.life = 8; p.size = .045; p.sizeVar = .4; p.speed = .14; p.angle = 270; p.spread = 30; p.wind = .06; p.turbulence = .2; p.spin = 110; p.fadeIn = 0; p.fadeOut = .05; p.colours = {0xd8782a, 0xd8782a, 0xc85a1e}; p.colourVar = .08; p.warm = true),
        K("hearts", QT_TRANSLATE_NOOP("Effects", "Hearts"), 0, .5, p.sprite = Sprite::Heart; p.w = .5; p.rate = 12; p.life = 3.5; p.size = .045; p.sizeVar = .5; p.speed = .28; p.spread = 20; p.turbulence = .08; p.fadeOut = .4; p.colours = {0xff3a6a, 0xff3a6a, 0xff7aa0}),
        K("fog", QT_TRANSLATE_NOOP("Effects", "Fog"), 0, .32, p.sprite = Sprite::Smoke; p.w = 1.3; p.h = .2; p.rate = 5; p.life = 12; p.size = .7; p.speed = .03; p.spread = 360; p.wind = .04; p.spin = 6; p.opacity = .16; p.fadeIn = .3; p.fadeOut = .4; p.colours = {0xd4dae0, 0xd4dae0, 0xd4dae0}; p.warm = true),
    };
#undef K
    return t;
}

QJsonObject toJson(const Particles &p)
{
    return {{"preset", p.preset}, {"sprite", int(p.sprite)}, {"w", p.w}, {"h", p.h}, {"rate", p.rate}, {"every", p.every}, {"life", p.life}, {"lifeVar", p.lifeVar},
            {"size", p.size}, {"sizeVar", p.sizeVar}, {"sizeEnd", p.sizeEnd}, {"speed", p.speed}, {"speedVar", p.speedVar}, {"angle", p.angle}, {"spread", p.spread},
            {"gravity", p.gravity}, {"drag", p.drag}, {"wind", p.wind}, {"turbulence", p.turbulence}, {"spin", p.spin}, {"opacity", p.opacity}, {"fadeIn", p.fadeIn}, {"fadeOut", p.fadeOut},
            {"additive", p.additive}, {"streak", p.streak}, {"colours", QJsonArray{p.colours[0], p.colours[1], p.colours[2]}}, {"colourVar", p.colourVar}, {"warm", p.warm}, {"seed", p.seed}};
}

Particles particlesFromJson(const QJsonObject &o)
{
    Particles p;
    p.preset = o["preset"].toString(); p.sprite = Sprite(std::clamp(o["sprite"].toInt(), 0, 8));
    p.w = num(o, "w", 0, 0, 4); p.h = num(o, "h", 0, 0, 4); p.rate = num(o, "rate", 60, 0, 5000); p.every = num(o, "every", 0, 0, 3600); if (p.every > 0) p.every = std::max(p.every, .05);
    p.life = num(o, "life", 2, .05, 60); p.lifeVar = num(o, "lifeVar", .3, 0, 1); p.size = num(o, "size", .02, .0005, 2); p.sizeVar = num(o, "sizeVar", .4, 0, 1); p.sizeEnd = num(o, "sizeEnd", 1, 0, 10);
    p.speed = num(o, "speed", .3, 0, 10); p.speedVar = num(o, "speedVar", .4, 0, 1); p.angle = num(o, "angle", 90, -3600, 3600); p.spread = num(o, "spread", 40, 0, 360);
    p.gravity = num(o, "gravity", 0, -10, 10); p.drag = num(o, "drag", 0, 0, 20); p.wind = num(o, "wind", 0, -10, 10); p.turbulence = num(o, "turbulence", 0, 0, 2); p.spin = num(o, "spin", 0, -3600, 3600);
    p.opacity = num(o, "opacity", 1, 0, 1); p.fadeIn = num(o, "fadeIn", .1, 0, 1); p.fadeOut = num(o, "fadeOut", .3, 0, 1); p.additive = num(o, "additive", 0, 0, 1); p.streak = num(o, "streak", 0, 0, .5);
    const auto c = o["colours"].toArray();
    for (int i = 0; i < 3; ++i) p.colours[size_t(i)] = c[i].toInt(0xffffff) & 0xffffff;
    p.colourVar = num(o, "colourVar", 0, 0, 1); p.warm = o["warm"].toBool(); p.seed = o["seed"].toInt(1);
    return p;
}

} // namespace omc
