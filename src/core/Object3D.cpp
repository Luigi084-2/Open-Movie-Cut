// SPDX-License-Identifier: GPL-3.0-or-later
#include "Object3D.h"
#include <QCoreApplication>
#include <QtMath>
#include <QJsonArray>
#include <algorithm>
#include <cmath>

namespace omc {

QString objectText(const char *s) { return QCoreApplication::translate("Object3D", s); }

double eased(double t, Ease e)
{
    t = std::clamp(t, 0.0, 1.0);
    switch (e) {
    case Ease::Linear: return t;
    case Ease::Smooth: return t * t * (3 - 2 * t);
    case Ease::Hold: return t < 1 ? 0 : 1;
    case Ease::Bounce: { // falls, then bounces three times
        constexpr double n = 7.5625, d = 2.75;
        if (t < 1 / d) return n * t * t;
        if (t < 2 / d) { t -= 1.5 / d; return n * t * t + 0.75; }
        if (t < 2.5 / d) { t -= 2.25 / d; return n * t * t + 0.9375; }
        t -= 2.625 / d; return n * t * t + 0.984375;
    }
    }
    return t;
}

// ---- path

static QVector3D spline(const Path3D &p, double s) // s in segments, Catmull-Rom
{
    const int n = int(p.points.size()), segs = p.closed ? n : n - 1;
    const int i = std::clamp(int(std::floor(s)), 0, segs - 1);
    const float t = float(s - i);
    auto at = [&](int k) {
        if (p.closed) return p.points[size_t(((k % n) + n) % n)];
        if (k < 0) return p.points[0] * 2 - p.points[1];                        // straight continuation at the ends
        if (k >= n) return p.points[size_t(n - 1)] * 2 - p.points[size_t(n - 2)];
        return p.points[size_t(k)];
    };
    const QVector3D a = at(i - 1), b = at(i), c = at(i + 1), d = at(i + 2);
    return 0.5f * ((2 * b) + (c - a) * t + (2 * a - 5 * b + 4 * c - d) * t * t + (3 * b - a - 3 * c + d) * t * t * t);
}

QVector3D Path3D::at(double u) const
{
    if (points.empty()) return {};
    if (points.size() == 1) return points[0];
    const int segs = int(closed ? points.size() : points.size() - 1);
    constexpr int kSteps = 24;
    std::vector<double> len(size_t(segs) * kSteps + 1, 0.0);
    QVector3D last = spline(*this, 0);
    for (size_t i = 1; i < len.size(); ++i) {
        const QVector3D q = spline(*this, double(i) / kSteps);
        len[i] = len[i - 1] + double((q - last).length());
        last = q;
    }
    const double want = std::clamp(u, 0.0, 1.0) * len.back();
    const size_t k = std::min(len.size() - 1, size_t(std::max<ptrdiff_t>(1, std::lower_bound(len.begin(), len.end(), want) - len.begin())));
    const double d = len[k] - len[k - 1];
    return spline(*this, std::min(double(segs), (double(k - 1) + (d > 0 ? (want - len[k - 1]) / d : 0)) / kSteps));
}

QVector3D Path3D::direction(double u) const
{
    const double e = 0.004;
    double a = u - e, b = u + e;
    if (closed) { a -= std::floor(a); b -= std::floor(b); }
    return (at(b) - at(a)).normalized();
}

double Actor::pathProgress(double f) const
{
    if (path.to <= path.from) return f < double(path.from) ? 0 : 1;
    const double t = std::clamp((f - double(path.from)) / double(path.to - path.from), 0.0, 1.0);
    if (t >= 1) return 1;
    const double turn = t * std::max(1, path.loops);
    // Several laps: only the very start and the very end are softened.
    if (path.loops <= 1) return eased(t, path.ease);
    if (path.ease != Ease::Smooth) return turn - std::floor(turn);
    const double all = eased(t, Ease::Smooth) * path.loops;
    return all - std::floor(all);
}

// ---- animation

static Pose mix(const Pose &a, const Pose &b, double t)
{
    auto m = [t](double p, double q) { return p + (q - p) * t; };
    return {m(a.x, b.x), m(a.y, b.y), m(a.z, b.z), m(a.rx, b.rx), m(a.ry, b.ry), m(a.rz, b.rz), m(a.scale, b.scale)};
}

Pose Actor::poseAt(double f) const
{
    if (keys.empty()) return pose;
    if (f <= double(keys.front().frame)) return keys.front().pose;
    for (size_t i = 1; i < keys.size(); ++i) {
        const auto &a = keys[i - 1], &b = keys[i];
        if (f < double(b.frame)) return mix(a.pose, b.pose, eased((f - double(a.frame)) / double(b.frame - a.frame), a.ease));
    }
    return keys.back().pose;
}

void Actor::setPose(double f, const Pose &p)
{
    if (keys.empty()) { pose = p; return; }
    const int64_t at = std::llround(f);
    auto it = std::lower_bound(keys.begin(), keys.end(), at, [](const PoseKey &k, int64_t v) { return k.frame < v; });
    if (it != keys.end() && it->frame == at) { it->pose = p; return; }
    keys.insert(it, {at, p, it == keys.begin() ? Ease::Smooth : std::prev(it)->ease});
}

QMatrix4x4 Actor::matrixAt(double f) const
{
    const Pose p = poseAt(f);
    QMatrix4x4 m;
    m.translate(float(p.x), float(p.y), float(p.z));
    if (path.points.size() > 1) {
        const double u = pathProgress(f);
        m.translate(path.at(u));
        if (path.orient) {
            const QVector3D d = path.direction(u);
            const float flat = std::hypot(d.x(), d.z());
            if (flat > 1e-4f || std::abs(d.y()) > 1e-4f) { // heading, then climb
                m.rotate(qRadiansToDegrees(std::atan2(d.x(), d.z())), 0, 1, 0);
                m.rotate(-qRadiansToDegrees(std::atan2(d.y(), flat)), 1, 0, 0);
            }
        }
    }
    m.rotate(float(p.ry), 0, 1, 0);
    m.rotate(float(p.rx), 1, 0, 0);
    m.rotate(float(p.rz), 0, 0, 1);
    m.scale(float(std::max(1e-4, p.scale)));
    if (zUp) m.rotate(-90, 1, 0, 0);
    return m;
}

void Actor::shiftTime(int64_t d)
{
    for (auto &k : keys) k.frame += d;
    for (auto &a : acts) a.frame += d;
    path.from += d; path.to += d;
}

void Actor::stretchTime(double k)
{
    for (auto &x : keys) x.frame = std::llround(double(x.frame) * k);
    keys.erase(std::unique(keys.begin(), keys.end(), [](auto &a, auto &b) { return a.frame == b.frame; }), keys.end());
    for (auto &a : acts) { a.frame = std::llround(double(a.frame) * k); a.speed = std::clamp(a.speed / k, 0.01, 100.0); }
    path.from = std::llround(double(path.from) * k); path.to = std::llround(double(path.to) * k);
}

void Actor::setAct(int64_t f, Act a)
{
    a.frame = f;
    auto it = std::lower_bound(acts.begin(), acts.end(), f, [](const Act &x, int64_t v) { return x.frame < v; });
    if (it != acts.end() && it->frame == f) *it = std::move(a); else acts.insert(it, std::move(a));
}

void Object3D::shiftTime(int64_t d)
{
    Actor::shiftTime(d);
    for (auto &x : extras) x.shiftTime(d);
    for (auto &k : cameraKeys) k.frame += d;
}

void Object3D::stretchTime(double k)
{
    Actor::stretchTime(k);
    for (auto &x : extras) x.stretchTime(k);
    for (auto &x : cameraKeys) x.frame = std::llround(double(x.frame) * k);
    cameraKeys.erase(std::unique(cameraKeys.begin(), cameraKeys.end(), [](auto &a, auto &b) { return a.frame == b.frame; }), cameraKeys.end());
}

// ---- camera

static Camera3D mix(const Camera3D &a, const Camera3D &b, double t)
{
    auto m = [t](double p, double q) { return p + (q - p) * t; };
    // Distance and angle in proportion: the movement looks even.
    auto g = [t](double p, double q) { return p * std::pow(q / p, t); };
    return {m(a.turn, b.turn), m(a.tilt, b.tilt), m(a.roll, b.roll), m(a.x, b.x), m(a.y, b.y), m(a.z, b.z), g(a.distance, b.distance), g(a.fov, b.fov), m(a.blur, b.blur), m(a.focus, b.focus)};
}

Camera3D Object3D::cameraAt(double f, double fps) const
{
    Camera3D c = camera;
    if (!cameraKeys.empty()) {
        c = f <= double(cameraKeys.front().frame) ? cameraKeys.front().camera : cameraKeys.back().camera;
        for (size_t i = 1; i < cameraKeys.size(); ++i) {
            const auto &a = cameraKeys[i - 1], &b = cameraKeys[i];
            if (f >= double(a.frame) && f < double(b.frame)) { c = mix(a.camera, b.camera, eased((f - double(a.frame)) / double(b.frame - a.frame), a.ease)); break; }
        }
    }
    if (shake > 0 && fps > 0) { // slow drift and small tremor, the same at every playing
        const double t = f / fps, k = shake * c.fov / 30;
        auto w = [t](double a, double b, double p) { return std::sin(t * a + p) * 0.6 + std::sin(t * b + p * 2.3) * 0.3 + std::sin(t * b * 2.7 + p * 4.1) * 0.1; };
        c.turn += 2.2 * k * w(1.3, 3.7, 0.4); c.tilt += 1.6 * k * w(1.7, 4.3, 2.1); c.roll += 1.2 * k * w(0.9, 3.1, 4.4);
        c.x += 0.012 * k * w(2.1, 5.3, 1.2); c.y += 0.012 * k * w(1.9, 4.9, 3.3);
    }
    return c;
}

void Object3D::setCamera(double f, const Camera3D &c)
{
    if (cameraKeys.empty()) { camera = c; return; }
    const int64_t at = std::llround(f);
    auto it = std::lower_bound(cameraKeys.begin(), cameraKeys.end(), at, [](const CameraKey &k, int64_t v) { return k.frame < v; });
    if (it != cameraKeys.end() && it->frame == at) { it->camera = c; return; }
    cameraKeys.insert(it, {at, c, it == cameraKeys.begin() ? Ease::Smooth : std::prev(it)->ease});
}

const std::vector<AnimationPreset> &cameraPresets()
{
    static const std::vector<AnimationPreset> v = {
        {"orbit", QT_TRANSLATE_NOOP("Object3D", "Full turn around")}, {"arc", QT_TRANSLATE_NOOP("Object3D", "Quarter turn around")}, {"in", QT_TRANSLATE_NOOP("Object3D", "Move closer")}, {"out", QT_TRANSLATE_NOOP("Object3D", "Move away")},
        {"rise", QT_TRANSLATE_NOOP("Object3D", "Crane, going up")}, {"travel", QT_TRANSLATE_NOOP("Object3D", "Sideways travelling")}, {"fly", QT_TRANSLATE_NOOP("Object3D", "Arrival from the sky")}, {"vertigo", QT_TRANSLATE_NOOP("Object3D", "Vertigo effect")},
        {"rack", QT_TRANSLATE_NOOP("Object3D", "Focus from front to back")}};
    return v;
}

void applyCamera(Object3D &o, const QString &id, int64_t a, int64_t b)
{
    const Camera3D c = o.cameraAt(double(a));
    b = std::max(a + 2, b);
    Camera3D p = c, q = c;
    Ease e = Ease::Smooth;
    if (id == "orbit") { q.turn += 360; e = Ease::Linear; }
    else if (id == "arc") { p.turn -= 45; q.turn += 45; }
    else if (id == "in") p.distance *= 2.4;
    else if (id == "out") q.distance *= 2.4;
    else if (id == "rise") { p.tilt = 2; q.tilt = std::min(80.0, std::max(c.tilt, 0.0) + 40); q.distance *= 1.25; }
    else if (id == "travel") { p.x -= 0.6; q.x += 0.6; e = Ease::Linear; }
    else if (id == "fly") { p.turn -= 150; p.tilt = 62; p.distance *= 4; }
    else if (id == "vertigo") { p.fov = 18; q.fov = 75; }
    else if (id == "rack") { p.blur = q.blur = std::max(c.blur, 0.5); p.focus = c.focus + 0.6; q.focus = c.focus - 0.6; }
    else return;
    o.cameraKeys = {{a, p, e}, {b, q, e}};
}

void Actor::paint(Scope s, int target, const Material &m)
{
    if (s == Scope::Object) paints.clear(); // a coat over everything
    else std::erase_if(paints, [&](const Paint &p) { return p.scope == s && p.target == target; });
    paints.push_back({s, s == Scope::Object ? 0 : target, m});
}

const std::vector<AnimationPreset> &animationPresets()
{
    static const std::vector<AnimationPreset> v = {
        {"turn", QT_TRANSLATE_NOOP("Object3D", "Turntable")}, {"swing", QT_TRANSLATE_NOOP("Object3D", "Gentle swing")}, {"grow", QT_TRANSLATE_NOOP("Object3D", "Grow and spin in")}, {"drop", QT_TRANSLATE_NOOP("Object3D", "Drop and bounce")},
        {"left", QT_TRANSLATE_NOOP("Object3D", "Enter from the left")}, {"right", QT_TRANSLATE_NOOP("Object3D", "Enter from the right")}, {"zoom", QT_TRANSLATE_NOOP("Object3D", "Fly in from the back")}, {"away", QT_TRANSLATE_NOOP("Object3D", "Fly away")},
        {"float", QT_TRANSLATE_NOOP("Object3D", "Float in the air")}, {"tumble", QT_TRANSLATE_NOOP("Object3D", "Tumble on every axis")}};
    return v;
}

void applyAnimation(Actor &o, const QString &id, int64_t a, int64_t b, double fps)
{
    const Pose p = o.poseAt(double(a));
    b = std::max(a + 2, b);
    const int64_t len = b - a, in = std::min<int64_t>(len, std::max<int64_t>(2, std::llround(1.4 * fps)));
    Pose q = p;
    o.keys.clear();
    auto key = [&](int64_t f, const Pose &x, Ease e = Ease::Smooth) { o.keys.push_back({f, x, e}); };
    if (id == "turn") { q.ry += 360; key(a, p, Ease::Linear); key(b, q, Ease::Linear); }
    else if (id == "tumble") { q.ry += 360; q.rx += 360; q.rz += 360; key(a, p, Ease::Linear); key(b, q, Ease::Linear); }
    else if (id == "swing" || id == "float") {
        const int n = std::max(1, int(std::lround(double(len) / (fps * (id == "float" ? 1.6 : 2))))); 
        for (int i = 0; i <= n; ++i) {
            Pose x = p;
            const double s = i == 0 ? 0 : i % 2 ? 1 : -1;
            if (id == "swing") x.ry += 28 * s; else { x.y += 0.035 * s; x.rz += 2.5 * s; x.ry += 6 * s; }
            key(a + len * i / n, x);
        }
    } else if (id == "grow") { q.scale = 0.001; q.ry -= 270; key(a, q); key(a + in, p); }
    else if (id == "drop") { q.y += 1.3; key(a, q, Ease::Bounce); key(a + in, p); }
    else if (id == "left") { q.x -= 1.8; q.ry -= 120; key(a, q); key(a + in, p); }
    else if (id == "right") { q.x += 1.8; q.ry += 120; key(a, q); key(a + in, p); }
    else if (id == "zoom") { q.z -= 14; q.ry -= 180; key(a, q); key(a + in, p); }
    else if (id == "away") { q.z -= 14; q.y += 1.5; q.ry += 180; key(b - in, p); key(b, q); }
    if (o.keys.empty()) o.pose = p;
}

// ---- materials

const std::vector<MaterialPreset> &materialPresets()
{
    auto m = [](const char *c, double metal, double rough, double coat = 0, double glass = 0, double glow = 0, int pattern = 0, double size = 1) {
        return Material{QColor(c), metal, rough, coat, glass, glow, pattern, size};
    };
    static const std::vector<MaterialPreset> v = {
        {"paint-red", QT_TRANSLATE_NOOP("Object3D", "Car paint, red"), QT_TRANSLATE_NOOP("Object3D", "Paint"), m("#b3060f", 0.35, 0.38, 1, 0, 0, 2)},
        {"paint-blue", QT_TRANSLATE_NOOP("Object3D", "Car paint, blue"), QT_TRANSLATE_NOOP("Object3D", "Paint"), m("#0b3a9e", 0.4, 0.38, 1, 0, 0, 2)},
        {"paint-black", QT_TRANSLATE_NOOP("Object3D", "Piano black"), QT_TRANSLATE_NOOP("Object3D", "Paint"), m("#08090b", 0, 0.3, 1)},
        {"paint-white", QT_TRANSLATE_NOOP("Object3D", "Pearl white"), QT_TRANSLATE_NOOP("Object3D", "Paint"), m("#eceae4", 0.05, 0.4, 1, 0, 0, 2, 0.6)},
        {"paint-matte", QT_TRANSLATE_NOOP("Object3D", "Matte paint"), QT_TRANSLATE_NOOP("Object3D", "Paint"), m("#4a5a52", 0, 0.75)},
        {"plastic-gloss", QT_TRANSLATE_NOOP("Object3D", "Glossy plastic"), QT_TRANSLATE_NOOP("Object3D", "Plastic"), m("#f0b400", 0, 0.16)},
        {"plastic-satin", QT_TRANSLATE_NOOP("Object3D", "Satin plastic"), QT_TRANSLATE_NOOP("Object3D", "Plastic"), m("#c8cdd4", 0, 0.38)},
        {"plastic-matte", QT_TRANSLATE_NOOP("Object3D", "Matte plastic"), QT_TRANSLATE_NOOP("Object3D", "Plastic"), m("#2a2d33", 0, 0.62)},
        {"print", QT_TRANSLATE_NOOP("Object3D", "3D print"), QT_TRANSLATE_NOOP("Object3D", "Plastic"), m("#ff7a1a", 0, 0.45, 0, 0, 0, 7)},
        {"rubber", QT_TRANSLATE_NOOP("Object3D", "Rubber"), QT_TRANSLATE_NOOP("Object3D", "Plastic"), m("#17181a", 0, 0.85)},
        {"chrome", QT_TRANSLATE_NOOP("Object3D", "Chrome"), QT_TRANSLATE_NOOP("Object3D", "Metal"), m("#e8ebee", 1, 0.03)},
        {"steel", QT_TRANSLATE_NOOP("Object3D", "Polished steel"), QT_TRANSLATE_NOOP("Object3D", "Metal"), m("#b9bdc2", 1, 0.18)},
        {"brushed", QT_TRANSLATE_NOOP("Object3D", "Brushed aluminium"), QT_TRANSLATE_NOOP("Object3D", "Metal"), m("#cdd0d4", 1, 0.32, 0, 0, 0, 1)},
        {"cast", QT_TRANSLATE_NOOP("Object3D", "Cast metal"), QT_TRANSLATE_NOOP("Object3D", "Metal"), m("#8d9094", 1, 0.6, 0, 0, 0, 6)},
        {"black-anodised", QT_TRANSLATE_NOOP("Object3D", "Black anodised"), QT_TRANSLATE_NOOP("Object3D", "Metal"), m("#26282c", 1, 0.4)},
        {"gold", QT_TRANSLATE_NOOP("Object3D", "Gold"), QT_TRANSLATE_NOOP("Object3D", "Metal"), m("#ffc65c", 1, 0.14)},
        {"copper", QT_TRANSLATE_NOOP("Object3D", "Copper"), QT_TRANSLATE_NOOP("Object3D", "Metal"), m("#f2a07c", 1, 0.2)},
        {"brass", QT_TRANSLATE_NOOP("Object3D", "Brass"), QT_TRANSLATE_NOOP("Object3D", "Metal"), m("#e0be6a", 1, 0.24)},
        {"glass", QT_TRANSLATE_NOOP("Object3D", "Clear glass"), QT_TRANSLATE_NOOP("Object3D", "Glass"), m("#f4fbff", 0, 0.02, 0, 0.95)},
        {"glass-smoke", QT_TRANSLATE_NOOP("Object3D", "Smoked glass"), QT_TRANSLATE_NOOP("Object3D", "Glass"), m("#3a4148", 0, 0.03, 0, 0.8)},
        {"glass-green", QT_TRANSLATE_NOOP("Object3D", "Coloured glass"), QT_TRANSLATE_NOOP("Object3D", "Glass"), m("#27c98a", 0, 0.03, 0, 0.75)},
        {"oak", QT_TRANSLATE_NOOP("Object3D", "Oak"), QT_TRANSLATE_NOOP("Object3D", "Wood and stone"), m("#b98a55", 0, 0.55, 0, 0, 0, 3)},
        {"walnut", QT_TRANSLATE_NOOP("Object3D", "Varnished walnut"), QT_TRANSLATE_NOOP("Object3D", "Wood and stone"), m("#6b4226", 0, 0.45, 0.8, 0, 0, 3)},
        {"carbon", QT_TRANSLATE_NOOP("Object3D", "Carbon fibre"), QT_TRANSLATE_NOOP("Object3D", "Wood and stone"), m("#1b1d20", 0.2, 0.4, 1, 0, 0, 4)},
        {"marble", QT_TRANSLATE_NOOP("Object3D", "Marble"), QT_TRANSLATE_NOOP("Object3D", "Wood and stone"), m("#ece9e4", 0, 0.2, 0.4, 0, 0, 5)},
        {"concrete", QT_TRANSLATE_NOOP("Object3D", "Concrete"), QT_TRANSLATE_NOOP("Object3D", "Wood and stone"), m("#9a9a96", 0, 0.9, 0, 0, 0, 6)},
        {"ceramic", QT_TRANSLATE_NOOP("Object3D", "Ceramic"), QT_TRANSLATE_NOOP("Object3D", "Wood and stone"), m("#f3f1ec", 0, 0.3, 0.7)},
        {"glow", QT_TRANSLATE_NOOP("Object3D", "Glowing"), QT_TRANSLATE_NOOP("Object3D", "Light"), m("#29d8ff", 0, 0.5, 0, 0, 2.2)}};
    return v;
}

// ---- file format

static QJsonArray vec(const QVector3D &v) { return {v.x(), v.y(), v.z()}; }
static QJsonArray poseArray(const Pose &p) { return {p.x, p.y, p.z, p.rx, p.ry, p.rz, p.scale}; }
static double num(const QJsonValue &v, double lo, double hi, double def = 0) { const double x = v.toDouble(def); return std::isfinite(x) ? std::clamp(x, lo, hi) : def; }
static Pose poseFrom(const QJsonArray &a)
{
    return {num(a[0], -1e4, 1e4), num(a[1], -1e4, 1e4), num(a[2], -1e4, 1e4), num(a[3], -1e6, 1e6), num(a[4], -1e6, 1e6), num(a[5], -1e6, 1e6), num(a[6], 1e-4, 1e3, 0.6)};
}

static QJsonObject actorToJson(const Actor &o)
{
    QJsonObject j{{"pose", poseArray(o.pose)}, {"zUp", o.zUp}};
    if (o.blend != 0.3) j["blend"] = o.blend;
    if (o.inPlace) j["inPlace"] = true;
    QJsonArray acts;
    for (auto &a : o.acts) { QJsonObject x{{"frame", double(a.frame)}, {"name", a.name}, {"speed", a.speed}, {"loop", a.loop}}; if (!a.file.isEmpty()) x["file"] = a.file; acts.append(x); }
    if (!acts.isEmpty()) j["acts"] = acts;
    QJsonArray keys, paints;
    for (auto &k : o.keys) keys.append(QJsonObject{{"frame", double(k.frame)}, {"pose", poseArray(k.pose)}, {"ease", int(k.ease)}});
    for (auto &p : o.paints) {
        const auto &m = p.material;
        paints.append(QJsonObject{{"scope", int(p.scope)}, {"target", p.target}, {"colour", m.colour.name()}, {"metal", m.metal}, {"rough", m.rough}, {"coat", m.coat},
            {"glass", m.glass}, {"glow", m.glow}, {"pattern", m.pattern}, {"patternSize", m.patternSize}});
    }
    if (!keys.isEmpty()) j["keys"] = keys;
    if (!paints.isEmpty()) j["paints"] = paints;
    if (!o.path.points.empty()) {
        QJsonArray pts;
        for (auto &p : o.path.points) pts.append(vec(p));
        j["path"] = QJsonObject{{"points", pts}, {"closed", o.path.closed}, {"orient", o.path.orient}, {"from", double(o.path.from)}, {"to", double(o.path.to)},
            {"loops", o.path.loops}, {"ease", int(o.path.ease)}};
    }
    return j;
}

static QJsonArray cameraArray(const Camera3D &c) { return {c.turn, c.tilt, c.roll, c.x, c.y, c.z, c.distance, c.fov, c.blur, c.focus}; }
static Camera3D cameraFrom(const QJsonArray &a)
{
    return {num(a[0], -1e6, 1e6), num(a[1], -90, 90, 12), num(a[2], -1e6, 1e6), num(a[3], -1e4, 1e4), num(a[4], -1e4, 1e4), num(a[5], -1e4, 1e4), num(a[6], 0.01, 1e4, 1), num(a[7], 3, 100, 30), num(a[8], 0, 1), num(a[9], -1e4, 1e4)};
}

QJsonObject toJson(const Object3D &o)
{
    QJsonObject j = actorToJson(o);
    for (auto &[k, v] : std::initializer_list<std::pair<QString, QJsonValue>>{{"light", o.light}, {"lightAngle", o.lightAngle}, {"lightHeight", o.lightHeight},
        {"lightPower", o.lightPower}, {"softness", o.softness}, {"shadow", o.shadow}, {"shadowPower", o.shadowPower}, {"reflection", o.reflection},
        {"ground", o.ground}, {"camera", cameraArray(o.camera)}, {"motionBlur", o.motionBlur}}) j[k] = v;
    if (o.shake > 0) j["shake"] = o.shake;
    if (o.backdrop) j["backdrop"] = true;
    j["floor"] = o.floor.name();
    QJsonArray keys, extras;
    for (auto &k : o.cameraKeys) keys.append(QJsonObject{{"frame", double(k.frame)}, {"camera", cameraArray(k.camera)}, {"ease", int(k.ease)}});
    if (!keys.isEmpty()) j["cameraKeys"] = keys;
    for (auto &x : o.extras) { QJsonObject e = actorToJson(x); e["media"] = x.mediaId; extras.append(e); }
    if (!extras.isEmpty()) j["extras"] = extras;
    return j;
}

static Ease easeFrom(const QJsonValue &v) { return Ease(std::clamp(v.toInt(1), 0, 3)); }

static void readActor(Actor &o, const QJsonObject &j)
{
    const auto ease = easeFrom;
    if (j.contains("pose")) o.pose = poseFrom(j["pose"].toArray());
    o.zUp = j["zUp"].toBool(true);
    o.blend = num(j["blend"], 0, 5, 0.3); o.inPlace = j["inPlace"].toBool();
    for (auto v : j["acts"].toArray()) { const auto a = v.toObject(); o.acts.push_back({int64_t(num(a["frame"], -1e12, 1e12)), a["file"].toString(), a["name"].toString(), num(a["speed"], 0.01, 100, 1), a["loop"].toBool(true)}); }
    std::stable_sort(o.acts.begin(), o.acts.end(), [](auto &a, auto &b) { return a.frame < b.frame; });
    for (auto v : j["keys"].toArray()) { const auto k = v.toObject(); o.keys.push_back({int64_t(num(k["frame"], -1e12, 1e12)), poseFrom(k["pose"].toArray()), ease(k["ease"])}); }
    std::stable_sort(o.keys.begin(), o.keys.end(), [](auto &a, auto &b) { return a.frame < b.frame; });
    o.keys.erase(std::unique(o.keys.begin(), o.keys.end(), [](auto &a, auto &b) { return a.frame == b.frame; }), o.keys.end());
    for (auto v : j["paints"].toArray()) {
        const auto p = v.toObject();
        Material m;
        if (const QColor c(p["colour"].toString()); c.isValid()) m.colour = c;
        m.metal = num(p["metal"], 0, 1); m.rough = num(p["rough"], 0, 1, 0.35); m.coat = num(p["coat"], 0, 1); m.glass = num(p["glass"], 0, 1); m.glow = num(p["glow"], 0, 20);
        m.pattern = std::clamp(p["pattern"].toInt(), 0, int(std::size(kPatterns)) - 1); m.patternSize = num(p["patternSize"], 0.05, 20, 1);
        o.paints.push_back({Scope(std::clamp(p["scope"].toInt(), 0, 2)), std::max(0, p["target"].toInt()), m});
    }
    const auto p = j["path"].toObject();
    for (auto v : p["points"].toArray()) { const auto a = v.toArray(); o.path.points.push_back({float(num(a[0], -1e3, 1e3)), float(num(a[1], -1e3, 1e3)), float(num(a[2], -1e3, 1e3))}); }
    o.path.closed = p["closed"].toBool(); o.path.orient = p["orient"].toBool(true);
    o.path.from = int64_t(num(p["from"], -1e12, 1e12)); o.path.to = int64_t(num(p["to"], -1e12, 1e12));
    o.path.loops = std::clamp(p["loops"].toInt(1), 1, 100); o.path.ease = ease(p["ease"]);
}

Object3D objectFromJson(const QJsonObject &j)
{
    Object3D o;
    readActor(o, j);
    o.light = std::clamp(j["light"].toInt(), 0, int(std::size(kLights)) - 1);
    o.lightAngle = num(j["lightAngle"], -360, 360, -40); o.lightHeight = num(j["lightHeight"], 0, 90, 50); o.lightPower = num(j["lightPower"], 0, 10, 1);
    o.softness = num(j["softness"], 0, 1, 0.4); o.shadow = j["shadow"].toBool(true); o.shadowPower = num(j["shadowPower"], 0, 1, 0.6);
    o.reflection = num(j["reflection"], 0, 1); o.ground = num(j["ground"], -100, 100, -0.3);
    if (j.contains("camera")) o.camera = cameraFrom(j["camera"].toArray());
    else { o.camera.tilt = num(j["tilt"], -90, 90, 12); o.camera.fov = num(j["fov"], 3, 100, 30); } // before 0.7
    o.shake = num(j["shake"], 0, 1); o.backdrop = j["backdrop"].toBool();
    if (const QColor c(j["floor"].toString()); c.isValid()) o.floor = c;
    o.motionBlur = j["motionBlur"].toBool(true);
    for (auto v : j["cameraKeys"].toArray()) { const auto k = v.toObject(); o.cameraKeys.push_back({int64_t(num(k["frame"], -1e12, 1e12)), cameraFrom(k["camera"].toArray()), easeFrom(k["ease"])}); }
    std::stable_sort(o.cameraKeys.begin(), o.cameraKeys.end(), [](auto &a, auto &b) { return a.frame < b.frame; });
    o.cameraKeys.erase(std::unique(o.cameraKeys.begin(), o.cameraKeys.end(), [](auto &a, auto &b) { return a.frame == b.frame; }), o.cameraKeys.end());
    for (auto v : j["extras"].toArray()) { const auto e = v.toObject(); Extra x; x.mediaId = e["media"].toString(); readActor(x, e); if (o.extras.size() < 63) o.extras.push_back(std::move(x)); }
    return o;
}

} // namespace omc
