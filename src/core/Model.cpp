// SPDX-License-Identifier: GPL-3.0-or-later
#include "Model.h"
#include "Edit.h"
#include "Retime.h"
#include "Curves.h"
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QUuid>
#include <algorithm>
#include <cmath>

namespace omc {

static constexpr int kFormatVersion = 10;

QString newId() { return QUuid::createUuid().toString(QUuid::Id128); }

QString MediaItem::soundInfo() const
{
    if (!hasAudio || !sampleRate) return {};
    QString s = codec;
    if (bits) s += QString(" · %1 bit").arg(bits);
    return s + (bits ? " / " : " · ") + QString("%1 kHz").arg(sampleRate / 1000.0);
}

QString MediaItem::name() const { return kind == MediaKind::Nest ? title : QFileInfo(path).fileName(); }

QString timecode(int64_t f, Rational fps)
{
    const int base = std::max(1, int(std::lround(fps.value())));
    const bool neg = f < 0;
    f = std::abs(f);
    const int64_t s = f / base;
    return QStringLiteral("%1%2:%3:%4:%5").arg(neg ? "-" : "")
        .arg(s / 3600, 2, 10, QChar('0')).arg(s / 60 % 60, 2, 10, QChar('0'))
        .arg(s % 60, 2, 10, QChar('0')).arg(f % base, 2, 10, QChar('0'));
}

double Clip::fadeGain(double frame) const
{
    const double p = frame - double(start), rest = double(length) - p;
    double g = 1;
    if (fadeIn > 0) g = std::min(g, p / double(fadeIn));
    if (fadeOut > 0) g = std::min(g, rest / double(fadeOut));
    return std::clamp(g, 0.0, 1.0);
}

Project Project::createDefault()
{
    Project p;
    for (const char *n : {"V2", "V1", "A1", "A2"})
        p.tracks.push_back({newId(), n, n[0] == 'V', false, false, false, {}});
    return p;
}

const MediaItem *Project::findMedia(const QString &id) const
{
    for (auto &m : media) if (m.id == id) return &m;
    return nullptr;
}

const Multicam *Project::findMulticam(const QString &id) const
{
    if (!id.isEmpty()) for (auto &m : multicams) if (m.id == id) return &m;
    return nullptr;
}

const Clip *Project::findClip(const QString &id, int *track) const
{
    for (size_t t = 0; t < tracks.size(); ++t)
        for (auto &c : tracks[t].clips)
            if (c.id == id) { if (track) *track = int(t); return &c; }
    return nullptr;
}

Clip *Project::findClip(const QString &id, int *track)
{
    return const_cast<Clip *>(std::as_const(*this).findClip(id, track));
}

int64_t Project::duration() const
{
    int64_t d = 0;
    for (auto &t : tracks) if (!t.clips.empty()) d = std::max(d, t.clips.back().end());
    return d;
}

int64_t Project::toFrames(double s) const { return int64_t(std::floor(s * fps.num / fps.den + 1e-6)); }

int64_t Project::sourceLength(const Clip &c) const
{
    const MediaItem *m = c.kind == ClipKind::Media ? findMedia(c.mediaId) : nullptr;
    if (!m || m->kind == MediaKind::Image || m->kind == MediaKind::Model || c.still >= 0) return INT64_MAX / 4;
    // Every frame that begins before the end: a change of rhythm must not leave holes between clips.
    return std::max<int64_t>(1, int64_t(std::ceil(Retime(c).local((c.mirror >= 0 ? c.mirror + m->lastPicture() : m->duration) / c.speed * fps.num / fps.den) - 0.05)));
}

double Project::sourceSeconds(const Clip &c, int64_t frame) const
{
    if (c.still >= 0) return c.still;
    const double u = double(c.in + frame - c.start), t = (c.ramp.empty() ? u : Retime(c).source(u)) * fps.den / fps.num * c.speed;
    return c.mirror >= 0 ? c.mirror - t : t;
}

static QJsonObject clipToJson(const Clip &c)
{
    QJsonObject o{{"id", c.id}, {"start", double(c.start)}, {"length", double(c.length)}, {"in", double(c.in)},
                  {"fadeIn", double(c.fadeIn)}, {"fadeOut", double(c.fadeOut)}, {"opacity", c.opacity},
                  {"volume", c.volume}, {"x", c.x}, {"y", c.y}, {"scale", c.scale}, {"rotation", c.rotation}};
    if (!c.linkId.isEmpty()) o["link"] = c.linkId;
    if (!c.camId.isEmpty()) o["multicam"] = c.camId;
    if (c.speed != 1) { o["speed"] = c.speed; o["keepPitch"] = c.keepPitch; }
    if (!c.ramp.empty()) { QJsonArray a; for (auto &x : c.ramp) { a.append(double(x.frame)); a.append(x.value); a.append(int(x.ease)); } o["ramp"] = a; o["keepPitch"] = c.keepPitch; }
    if (c.mirror >= 0) o["mirror"] = c.mirror;
    if (c.still >= 0) o["still"] = c.still;
    if (c.fill != Fill::Repeat) o["fill"] = int(c.fill);
    if (c.key != Key()) o["key"] = toJson(c.key);
    if (c.mask.shape != MaskShape::None) o["mask"] = toJson(c.mask);
    if (!c.grade.neutral()) o["grade"] = toJson(c.grade);
    if (!c.fx.neutral()) o["fx"] = toJson(c.fx);
    if (!c.curves.empty()) {
        QJsonObject all;
        for (auto &[id, k] : c.curves) { QJsonArray a; for (auto &x : k) { a.append(double(x.frame)); a.append(x.value); a.append(int(x.ease)); } all[id] = a; }
        o["curves"] = all;
    }
    if (!c.sound.neutral()) o["sound"] = toJson(c.sound);
    if (!c.in_.type.isEmpty()) { o["transitionIn"] = c.in_.type; o["transitionInLength"] = double(c.in_.length); }
    if (!c.out_.type.isEmpty()) { o["transitionOut"] = c.out_.type; o["transitionOutLength"] = double(c.out_.length); }
    if (!c.trackers.empty()) { QJsonArray a; for (auto &t : c.trackers) a.append(toJson(t)); o["trackers"] = a; }
    if (!c.followId.isEmpty()) { o["follow"] = c.followId; o["followScale"] = c.followScale; o["followRotation"] = c.followRotation; }
    if (!c.lockId.isEmpty()) o["lock"] = c.lockId;
    if (c.object) o["object"] = toJson(*c.object);
    if (c.blend != Blend::Normal) o["blend"] = blendDefs()[size_t(c.blend)].id;
    if (c.matte != Matte::None) o["matte"] = int(c.matte);
    if (c.shape) { o["type"] = "shape"; o["shape"] = toJson(*c.shape); }
    else if (c.kind == ClipKind::Adjust) o["type"] = "effects";
    else if (c.kind == ClipKind::Particles) { o["type"] = "particles"; if (c.particles) o["particles"] = toJson(*c.particles); }
    else if (c.kind == ClipKind::Title) {
        o["type"] = "title"; o["text"] = c.text; o["font"] = c.font; o["textSize"] = c.textSize;
        o["color"] = c.color.name(QColor::HexArgb); o["bold"] = c.bold; o["shadow"] = c.shadow;
        if (!(c.style == TextStyle())) o["style"] = toJson(c.style);
        if (!(c.motion == TextMotion())) o["motion"] = toJson(c.motion);
    } else { o["type"] = "media"; o["media"] = c.mediaId; }
    return o;
}

static Clip clipFromJson(const QJsonObject &o)
{
    Clip c;
    auto i = [&](const char *k) { return int64_t(std::clamp(o[k].toDouble(), 0.0, 1e12)); };
    c.id = o["id"].toString(); if (c.id.isEmpty()) c.id = newId();
    c.linkId = o["link"].toString();
    const QString type = o["type"].toString();
    c.kind = type == "title" ? ClipKind::Title : type == "effects" ? ClipKind::Adjust : type == "particles" ? ClipKind::Particles : type == "shape" ? ClipKind::Shape : ClipKind::Media;
    if (c.kind == ClipKind::Particles) c.particles.set(particlesFromJson(o["particles"].toObject()));
    if (c.kind == ClipKind::Shape) c.shape.set(shapeFromJson(o["shape"].toObject()));
    if (o.contains("style")) c.style = textStyleFromJson(o["style"].toObject());
    if (o.contains("motion")) c.motion = textMotionFromJson(o["motion"].toObject());
    for (auto &b : blendDefs()) if (o["blend"].toString() == QLatin1String(b.id)) c.blend = b.mode;
    c.matte = Matte(std::clamp(o["matte"].toInt(), 0, 4));
    if (o.contains("fx")) c.fx = fxFromJson(o["fx"].toObject());
    const auto curves = o["curves"].toObject();
    for (auto i = curves.begin(); i != curves.end(); ++i) {
        const Param *p = findParam(i.key());
        const auto a = i.value().toArray();
        Curve k;
        for (int n = 0; p && n + 2 < a.size(); n += 3) k.push_back({int64_t(std::clamp(a[n].toDouble(), -1e12, 1e12)), std::clamp(a[n + 1].toDouble(), p->lo, p->hi), Ease(std::clamp(a[n + 2].toInt(), 0, 3))});
        std::stable_sort(k.begin(), k.end(), [](auto &x, auto &y) { return x.frame < y.frame; });
        k.erase(std::unique(k.begin(), k.end(), [](auto &x, auto &y) { return x.frame == y.frame; }), k.end());
        if (!k.empty()) c.curves[i.key()] = std::move(k);
    }
    c.mediaId = o["media"].toString(); c.camId = o["multicam"].toString();
    c.start = i("start"); c.length = std::max<int64_t>(1, i("length")); c.in = i("in");
    c.speed = std::clamp(o["speed"].toDouble(1), kMinSpeed, kMaxSpeed); c.keepPitch = o["keepPitch"].toBool(true);
    for (const auto a = o["ramp"].toArray(); int(c.ramp.size()) * 3 + 2 < a.size() && c.ramp.size() < 1000;) {
        const int n = int(c.ramp.size()) * 3;
        c.ramp.push_back({int64_t(std::clamp(a[n].toDouble(), -1e9, 1e9)), std::clamp(a[n + 1].toDouble(1), kMinRamp, kMaxRamp), Ease(std::clamp(a[n + 2].toInt(), 0, 3))});
    }
    std::stable_sort(c.ramp.begin(), c.ramp.end(), [](auto &x, auto &y) { return x.frame < y.frame; });
    c.ramp.erase(std::unique(c.ramp.begin(), c.ramp.end(), [](auto &x, auto &y) { return x.frame == y.frame; }), c.ramp.end());
    c.mirror = std::clamp(o["mirror"].toDouble(-1), -1.0, 1e9); c.still = std::clamp(o["still"].toDouble(-1), -1.0, 1e9);
    c.fill = Fill(std::clamp(o["fill"].toInt(), 0, 2));
    c.fadeIn = std::min(i("fadeIn"), c.length); c.fadeOut = std::min(i("fadeOut"), c.length - c.fadeIn);
    c.opacity = std::clamp(o["opacity"].toDouble(1), 0.0, 1.0);
    c.volume = std::clamp(o["volume"].toDouble(1), 0.0, 4.0);
    c.x = o["x"].toDouble(); c.y = o["y"].toDouble();
    c.scale = std::clamp(o["scale"].toDouble(1), 0.01, 20.0); c.rotation = o["rotation"].toDouble();
    c.text = o["text"].toString(); c.font = o["font"].toString();
    c.textSize = std::clamp(o["textSize"].toDouble(0.09), 0.01, 1.0);
    if (QColor col(o["color"].toString()); col.isValid()) c.color = col;
    if (o.contains("key")) c.key = keyFromJson(o["key"].toObject());
    if (o.contains("mask")) c.mask = maskFromJson(o["mask"].toObject());
    if (o.contains("grade")) c.grade = gradeFromJson(o["grade"].toObject());
    if (o.contains("sound")) c.sound = soundFromJson(o["sound"].toObject());
    c.in_ = {o["transitionIn"].toString(), i("transitionInLength")};
    c.out_ = {o["transitionOut"].toString(), i("transitionOutLength")};
    for (auto t : o["trackers"].toArray()) c.trackers.push_back(trackerFromJson(t.toObject()));
    c.followId = o["follow"].toString(); c.followScale = o["followScale"].toBool(true); c.followRotation = o["followRotation"].toBool();
    c.lockId = o["lock"].toString();
    if (o.contains("object")) c.object.set(objectFromJson(o["object"].toObject()));
    c.bold = o["bold"].toBool(true); c.shadow = o["shadow"].toBool(true);
    return c;
}

static QJsonArray tracksToJson(const std::vector<Track> &tracks)
{
    QJsonArray ts;
    for (auto &t : tracks) {
        QJsonArray cs;
        for (auto &c : t.clips) cs.append(clipToJson(c));
        ts.append(QJsonObject{{"id", t.id}, {"name", t.name}, {"video", t.video}, {"muted", t.muted}, {"locked", t.locked}, {"subtitles", t.subtitles}, {"clips", cs}});
    }
    return ts;
}

static bool tracksFromJson(const QJsonArray &a, std::vector<Track> &out)
{
    for (auto v : a) {
        const auto j = v.toObject();
        Track t{j["id"].toString(), j["name"].toString(), j["video"].toBool(), j["muted"].toBool(), j["locked"].toBool(), j["subtitles"].toBool(), {}};
        if (t.id.isEmpty()) t.id = newId();
        for (auto c : j["clips"].toArray()) t.clips.push_back(clipFromJson(c.toObject()));
        std::sort(t.clips.begin(), t.clips.end(), [](auto &a, auto &b) { return a.start < b.start; });
        for (size_t i = 1; i < t.clips.size(); ++i) if (t.clips[i].start < t.clips[i - 1].end()) return false;
        out.push_back(std::move(t));
    }
    if (out.empty()) out = Project::createDefault().tracks;
    return true;
}

QJsonObject Project::toJson(const QString &dir) const
{
    if (!inside.isEmpty()) return edit::mainOf(*this).toJson(dir); // a file always holds the film itself
    static const char *kinds[] = {"video", "audio", "image", "model", "nest"};
    QJsonArray ms;
    for (auto &m : media) {
        QJsonObject o{{"id", m.id}, {"path", m.path}, {"kind", kinds[int(m.kind)]}, {"width", m.width}, {"height", m.height},
                      {"fpsNum", m.fps.num}, {"fpsDen", m.fps.den}, {"duration", m.duration}, {"hasAudio", m.hasAudio},
                      {"sampleRate", m.sampleRate}, {"bits", m.bits}, {"codec", m.codec}, {"colour", m.colour}, {"depth", m.depth}};
        if (m.sequence) o["sequence"] = true;
        if (m.nest) { o["title"] = m.title; o["tracks"] = tracksToJson(*m.nest); }
        if (m.kind == MediaKind::Model) o["unitHeight"] = m.unitHeight;
        if (!dir.isEmpty() && !m.nest) o["relative"] = QDir(dir).relativeFilePath(m.path);
        ms.append(o);
    }
    QJsonArray cams;
    for (auto &m : multicams) {
        QJsonArray a;
        for (auto &k : m.angles) a.append(QJsonObject{{"media", k.mediaId}, {"offset", k.offset}});
        cams.append(QJsonObject{{"id", m.id}, {"name", m.name}, {"angles", a}});
    }
    // Files of movements, also as seen from the project: it may be opened on another computer.
    QJsonObject motions;
    if (!dir.isEmpty()) edit::eachTracks(*this, [&](const std::vector<Track> &tracks) { for (auto &t : tracks) for (auto &c : t.clips) if (c.object) for (int i = 0; i < c.object->actors(); ++i)
        for (auto &a : c.object->actor(i).acts) if (!a.file.isEmpty()) motions[a.file] = QDir(dir).relativeFilePath(a.file); });
    return {{"motions", motions}, {"multicams", cams}, {"format", "open-movie-cut"}, {"version", kFormatVersion}, {"width", width}, {"height", height},
            {"fpsNum", fps.num}, {"fpsDen", fps.den}, {"sampleRate", sampleRate}, {"hdr", hdr}, {"media", ms}, {"tracks", tracksToJson(tracks)}};
}

bool Project::fromJson(const QJsonObject &o, Project &out, QString *error, const QString &dir)
{
    auto fail = [&](const QString &e) { if (error) *error = e; return false; };
    if (o["format"].toString() != "open-movie-cut")
        return fail(QCoreApplication::translate("Project", "This is not an Open-Movie-Cut project."));
    if (o["version"].toInt() > kFormatVersion)
        return fail(QCoreApplication::translate("Project", "This project was created with a newer version of Open-Movie-Cut."));
    auto fpsOf = [](const QJsonObject &j) {
        Rational r{j["fpsNum"].toInt(25), j["fpsDen"].toInt(1)};
        return r.num > 0 && r.den > 0 && r.value() >= 1 && r.value() <= 1000 ? r : Rational{25, 1};
    };
    Project p;
    p.width = std::clamp(o["width"].toInt(1920), 16, 8192) & ~1;
    p.height = std::clamp(o["height"].toInt(1080), 16, 8192) & ~1;
    p.fps = fpsOf(o);
    p.sampleRate = o["sampleRate"].toInt(48000);
    p.hdr = o["hdr"].toBool();
    if (std::find(std::begin(kSampleRates), std::end(kSampleRates), p.sampleRate) == std::end(kSampleRates)) p.sampleRate = 48000;
    for (auto v : o["media"].toArray()) {
        const auto j = v.toObject();
        MediaItem m;
        m.id = j["id"].toString(); m.path = j["path"].toString();
        if (!QFileInfo::exists(m.path) && !dir.isEmpty() && j.contains("relative")) {
            const QString alt = QDir::cleanPath(QDir(dir).absoluteFilePath(j["relative"].toString()));
            if (QFileInfo::exists(alt)) m.path = alt;
        }
        const auto k = j["kind"].toString();
        m.kind = k == "audio" ? MediaKind::Audio : k == "image" ? MediaKind::Image : k == "model" ? MediaKind::Model : k == "nest" ? MediaKind::Nest : MediaKind::Video;
        m.unitHeight = std::clamp(j["unitHeight"].toDouble(0.5), 0.0, 0.5);
        m.width = j["width"].toInt(); m.height = j["height"].toInt(); m.fps = fpsOf(j);
        m.duration = j["duration"].toDouble(); m.hasAudio = j["hasAudio"].toBool();
        m.sampleRate = j["sampleRate"].toInt(); m.bits = j["bits"].toInt(); m.codec = j["codec"].toString();
        m.colour = j["colour"].toString("rec709"); m.depth = std::clamp(j["depth"].toInt(8), 1, 32); m.sequence = j["sequence"].toBool();
        if (m.kind == MediaKind::Nest) {
            std::vector<Track> inner;
            if (!tracksFromJson(j["tracks"].toArray(), inner)) return fail(QCoreApplication::translate("Project", "The project file is damaged (overlapping clips)."));
            m.title = j["title"].toString(); m.nest.set(std::move(inner));
        }
        p.media.push_back(m);
    }
    for (auto v : o["multicams"].toArray()) {
        const auto j = v.toObject();
        Multicam m{j["id"].toString(), j["name"].toString(), {}};
        for (auto a : j["angles"].toArray())
            if (const QString id = a.toObject()["media"].toString(); p.findMedia(id)) m.angles.push_back({id, std::clamp(a.toObject()["offset"].toDouble(), -1e6, 1e6)});
        if (!m.id.isEmpty() && !m.angles.empty()) p.multicams.push_back(std::move(m));
    }
    if (!tracksFromJson(o["tracks"].toArray(), p.tracks)) return fail(QCoreApplication::translate("Project", "The project file is damaged (overlapping clips)."));
    // An edit that would contain itself can only come from a damaged file.
    for (auto &m : p.media) if (m.nest && edit::contains(p, m.id, m.id)) m.nest.set(createDefault().tracks);
    edit::refreshNests(p);
    const auto motions = o["motions"].toObject();
    edit::editTracks(p, [&](std::vector<Track> &tracks) { for (auto &t : tracks) for (auto &c : t.clips) if (c.object) {
        auto moved = [&](const QString &f) { const QString alt = QDir::cleanPath(QDir(dir).absoluteFilePath(motions[f].toString())); return !dir.isEmpty() && motions.contains(f) && !QFileInfo::exists(f) && QFileInfo::exists(alt) ? alt : f; };
        bool any = false;
        for (int i = 0; i < c.object->actors(); ++i) for (auto &a : c.object->actor(i).acts) any |= moved(a.file) != a.file;
        if (any) c.object.edit([&](Object3D &x) { for (int i = 0; i < x.actors(); ++i) for (auto &a : x.actor(i).acts) a.file = moved(a.file); });
    } });
    out = std::move(p);
    return true;
}

} // namespace omc
