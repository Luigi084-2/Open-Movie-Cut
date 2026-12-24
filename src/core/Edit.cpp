// SPDX-License-Identifier: GPL-3.0-or-later
#include "Edit.h"
#include "Curves.h"
#include <QFileInfo>
#include <QHash>
#include <QSet>
#include <algorithm>
#include <cmath>

namespace omc::edit {

static void sortTrack(Track &t)
{
    std::sort(t.clips.begin(), t.clips.end(), [](auto &a, auto &b) { return a.start < b.start; });
}

static void fitFades(Clip &c)
{
    c.fadeIn = std::clamp<int64_t>(c.fadeIn, 0, c.length);
    c.fadeOut = std::clamp<int64_t>(c.fadeOut, 0, c.length - c.fadeIn);
}

QStringList withLinked(const Project &p, const QStringList &ids)
{
    QSet<QString> links;
    QStringList out = ids;
    for (auto &id : ids)
        if (auto *c = p.findClip(id); c && !c->linkId.isEmpty()) links.insert(c->linkId);
    for (auto &t : p.tracks)
        for (auto &c : t.clips)
            if (links.contains(c.linkId) && !out.contains(c.id)) out << c.id;
    return out;
}

QStringList picked(const Project &p, const QString &id)
{
    int t = -1;
    const Clip *c = p.findClip(id, &t);
    return c && !c->camId.isEmpty() && p.tracks[size_t(t)].video ? QStringList{id} : withLinked(p, {id});
}

// Right-hand part of a clip cut at frame.
static Clip tail(const Clip &c, int64_t frame)
{
    Clip r = c;
    r.id = newId();
    r.in += frame - c.start;
    r.length = c.end() - frame;
    r.start = frame;
    r.fadeIn = 0;
    r.in_ = {};
    fitFades(r);
    return r;
}

static void cutHead(Clip &c, int64_t frame) // keep [start, frame)
{
    c.length = frame - c.start;
    c.fadeOut = 0;
    c.out_ = {};
    fitFades(c);
}

void clearRange(Track &t, int64_t a, int64_t b)
{
    if (b <= a) return;
    std::vector<Clip> out;
    for (auto &c : t.clips) {
        if (c.end() <= a || c.start >= b) { out.push_back(c); continue; }
        if (c.end() > b) { // the remaining right part keeps its id only if it is the sole survivor
            Clip r = tail(c, b);
            if (c.start >= a) r.id = c.id;
            else r.linkId.clear();
            out.push_back(r);
        }
        if (c.start < a) { Clip l = c; cutHead(l, a); out.push_back(l); }
    }
    t.clips = std::move(out);
    sortTrack(t);
}

void place(Project &p, int track, Clip c)
{
    auto &t = p.tracks[size_t(track)];
    c.start = std::max<int64_t>(0, c.start);
    clearRange(t, c.start, c.end());
    t.clips.push_back(std::move(c));
    sortTrack(t);
}

int nthOfTrack(const Project &p, int track)
{
    const bool v = p.tracks[size_t(track)].video;
    int n = 0;
    if (v) { for (size_t i = size_t(track) + 1; i < p.tracks.size(); ++i) n += p.tracks[i].video; }
    else for (int i = 0; i < track; ++i) n += !p.tracks[size_t(i)].video;
    return n;
}

int addTrack(Project &p, bool video)
{
    int n = 1;
    for (auto &t : p.tracks) n += t.video == video;
    Track t{newId(), QString(video ? "V%1" : "A%1").arg(n), video, false, false, {}};
    if (video) { p.tracks.insert(p.tracks.begin(), t); return 0; }
    p.tracks.push_back(t);
    return int(p.tracks.size()) - 1;
}

int ensureTrack(Project &p, bool video, int nth)
{
    nth = std::max(0, nth);
    for (;;) {
        for (size_t i = 0; i < p.tracks.size(); ++i)
            if (p.tracks[i].video == video && nthOfTrack(p, int(i)) == nth) return int(i);
        addTrack(p, video);
    }
}

bool removeTrack(Project &p, int track)
{
    const bool v = p.tracks[size_t(track)].video;
    if (std::count_if(p.tracks.begin(), p.tracks.end(), [&](auto &t) { return t.video == v; }) < 2) return false;
    p.tracks.erase(p.tracks.begin() + track);
    int total = 0, i = 0;
    for (auto &t : p.tracks) total += t.video;
    int a = 0;
    for (auto &t : p.tracks) t.name = t.video ? QString("V%1").arg(total - i++) : QString("A%1").arg(++a);
    return true;
}

static int freeTrack(Project &p, bool video, int nth) // skips locked tracks
{
    int t = ensureTrack(p, video, nth);
    while (p.tracks[size_t(t)].locked) t = ensureTrack(p, video, ++nth);
    return t;
}

static QStringList placeMulticam(Project &, const Multicam &, int64_t at, int nth);

static bool pointsUpAlongZ(const QString &path) { return !QStringList{"obj", "glb", "gltf", "fbx"}.contains(QFileInfo(path).suffix().toLower()); }

QStringList addMedia(Project &p, const QString &mediaId, int64_t at, int nth)
{
    if (const Multicam *m = p.findMulticam(mediaId)) return placeMulticam(p, Multicam(*m), at, nth);
    const MediaItem *found = p.findMedia(mediaId);
    if (!found) return {};
    const MediaItem m = *found;
    Clip c;
    c.mediaId = mediaId;
    c.start = std::max<int64_t>(0, at);
    const bool model = m.kind == MediaKind::Model;
    c.length = m.kind == MediaKind::Image || model ? std::max<int64_t>(1, p.toFrames(5)) : std::max<int64_t>(1, p.toFrames(m.duration + 0.05 / p.fps.value())); // containers round the time to the millisecond
    if (m.kind == MediaKind::Video && m.hasAudio) c.linkId = newId();
    if (model) {
        Object3D o;
        o.zUp = pointsUpAlongZ(m.path);
        o.pose.ry = -30;
        o.ground = -m.unitHeight * o.pose.scale; // standing on the floor
        c.object.set(o);
        // On top of the video, never in its place.
        for (;; ++nth) {
            const auto &t = p.tracks[size_t(freeTrack(p, true, nth))];
            if (std::none_of(t.clips.begin(), t.clips.end(), [&](auto &k) { return k.start < c.end() && k.end() > c.start; })) break;
        }
    }
    QStringList ids;
    if (m.kind != MediaKind::Audio) {
        c.id = newId(); ids << c.id;
        place(p, freeTrack(p, true, nth), c);
    }
    if (m.hasAudio) {
        c.id = newId(); ids << c.id;
        place(p, freeTrack(p, false, nth), c);
    }
    return ids;
}

int addActor(Project &p, const QString &clip, const QString &mediaId)
{
    Clip *c = p.findClip(clip);
    const MediaItem *m = p.findMedia(mediaId);
    if (!c || !c->object || !m || m->kind != MediaKind::Model || c->object->actors() >= 64) return -1;
    int n = 0;
    c->object.edit([&](Object3D &o) {
        Extra x;
        x.mediaId = mediaId; x.zUp = pointsUpAlongZ(m->path);
        const Pose main = o.poseAt(double(c->in));
        x.pose.scale = main.scale * 0.7; x.pose.ry = main.ry;
        // To the right, then to the left, a little further each time.
        n = o.actors();
        const double side = (n % 2 ? 1 : -1) * ((n + 1) / 2) * 0.45;
        x.pose.x = main.x + side; x.pose.z = main.z; x.pose.y = o.ground + m->unitHeight * x.pose.scale;
        o.extras.push_back(std::move(x));
    });
    return n;
}

void removeActor(Project &p, const QString &clip, int actor)
{
    Clip *c = p.findClip(clip);
    if (!c || !c->object || actor < 0 || actor >= c->object->actors() || c->object->extras.empty()) return;
    QString first = c->mediaId;
    c->object.edit([&](Object3D &o) {
        if (actor) { o.extras.erase(o.extras.begin() + (actor - 1)); return; }
        const Extra x = o.extras.front(); // the next one takes the place of the main one
        o.extras.erase(o.extras.begin());
        static_cast<Actor &>(o) = x;
        first = x.mediaId;
    });
    c->mediaId = first;
}

QString addObjectOn(Project &p, const QString &clip, const QString &tracker, const QString &mediaId)
{
    int t = -1;
    const Clip *c = p.findClip(clip, &t);
    const MediaItem *m = p.findMedia(mediaId), *film = c ? p.findMedia(c->mediaId) : nullptr;
    if (!c || !film || !m || m->kind != MediaKind::Model) return {};
    const Tracker *k = nullptr;
    for (auto &x : c->trackers) if (x.id == tracker && x.motion) k = &x;
    if (!k) return {};
    // As large as the followed object when the clip starts.
    const auto at = k->motion->at(p.sourceSeconds(*c, c->start));
    const QSizeF fit = QSizeF(film->width, film->height).scaled(QSizeF(p.width, p.height), Qt::KeepAspectRatio) * c->scale;
    const double size = std::clamp(std::max(at.w * fit.width(), at.h * fit.height()) / p.height, 0.03, 1.5), half = m->unitHeight;
    const int64_t start = c->start, length = c->length;
    const QStringList ids = addMedia(p, mediaId, start, nthOfTrack(p, t) + 1);
    Clip *n = ids.isEmpty() ? nullptr : p.findClip(ids[0], &t);
    if (!n) return {};
    int64_t end = start + length;
    for (auto &x : p.tracks[size_t(t)].clips) if (x.id != n->id && x.start >= start) end = std::min(end, x.start);
    n->length = std::max<int64_t>(1, end - start);
    n->followId = tracker; n->followRotation = true;
    n->object.edit([&](Object3D &o) { o.pose.scale = size; o.ground = -half * size; o.shadow = false; }); // it floats
    return n->id;
}

// First track, from this one up, with nothing on [at, at + length): a new title never erases another one.
static int freeRoom(Project &p, int nth, int64_t at, int64_t length)
{
    for (;; ++nth) {
        const int t = freeTrack(p, true, nth);
        nth = nthOfTrack(p, t);
        const auto &c = p.tracks[size_t(t)].clips;
        if (std::none_of(c.begin(), c.end(), [&](auto &k) { return k.start < at + length && k.end() > at; })) return t;
    }
}

QString addAdjust(Project &p, int64_t at, int64_t length, int nth)
{
    Clip c;
    c.id = newId(); c.kind = ClipKind::Adjust; c.start = at; c.length = std::max<int64_t>(1, length);
    place(p, freeRoom(p, nth, c.start, c.length), c);
    return c.id;
}

QString addParticles(Project &p, const QString &preset, int64_t at, int64_t length, int nth)
{
    for (auto &k : particlePresets()) {
        if (preset != QLatin1String(k.id)) continue;
        Clip c;
        c.id = newId(); c.kind = ClipKind::Particles; c.start = at; c.length = std::max<int64_t>(1, length);
        c.particles.set(k.p); c.x = k.x; c.y = k.y;
        place(p, freeRoom(p, nth, c.start, c.length), c);
        return c.id;
    }
    return {};
}

QString addShape(Project &p, const QString &preset, int64_t at, int64_t length, int nth)
{
    Clip c;
    c.id = newId(); c.kind = ClipKind::Shape; c.start = at; c.length = std::max<int64_t>(1, length);
    c.shape.set({});
    for (auto &k : shapePresets()) if (preset == QLatin1String(k.id)) k.apply(c, p.fps.value());
    place(p, freeRoom(p, nth, c.start, c.length), c);
    return c.id;
}

QString addTitle(Project &p, const QString &text, int64_t at, int64_t length, int nth)
{
    Clip c;
    c.id = newId(); c.kind = ClipKind::Title; c.text = text;
    c.start = at; c.length = std::max<int64_t>(1, length);
    place(p, freeRoom(p, nth, c.start, c.length), c);
    return c.id;
}

void move(Project &p, const QStringList &idsIn, int64_t df, int dv, int da)
{
    struct Moved { Clip c; bool video; int nth; };
    std::vector<Moved> moved;
    const auto ids = withLinked(p, idsIn);
    int64_t minStart = INT64_MAX;
    int minV = INT32_MAX, minA = INT32_MAX;
    for (size_t t = 0; t < p.tracks.size(); ++t) {
        auto &tr = p.tracks[t];
        if (tr.locked) continue;
        const int nth = nthOfTrack(p, int(t));
        for (auto &c : tr.clips) if (ids.contains(c.id)) {
            moved.push_back({c, tr.video, nth});
            minStart = std::min(minStart, c.start);
            (tr.video ? minV : minA) = std::min(tr.video ? minV : minA, nth);
        }
    }
    if (moved.empty()) return;
    df = std::max(df, -minStart);
    dv = std::max(dv, minV == INT32_MAX ? 0 : -minV);
    da = std::max(da, minA == INT32_MAX ? 0 : -minA);
    // A locked destination cancels the vertical part of the move.
    for (auto &m : moved)
        for (size_t t = 0; t < p.tracks.size(); ++t)
            if (p.tracks[t].locked && p.tracks[t].video == m.video && nthOfTrack(p, int(t)) == m.nth + (m.video ? dv : da))
                (m.video ? dv : da) = 0;
    for (auto &t : p.tracks)
        if (!t.locked) std::erase_if(t.clips, [&](auto &c) { return ids.contains(c.id); });
    for (auto &m : moved) {
        m.c.start += df;
        place(p, ensureTrack(p, m.video, m.nth + (m.video ? dv : da)), m.c);
    }
}

void trim(Project &p, const QString &id, Edge edge, int64_t frame)
{
    int track = -1;
    const Clip *ref = p.findClip(id, &track);
    if (!ref || p.tracks[size_t(track)].locked) return;
    const int64_t was = edge == Edge::Left ? ref->start : ref->end();
    // Between two angles of a multicam, the cut itself moves: no hole, no loss of sync.
    if (!ref->camId.isEmpty()) {
        const auto &t = p.tracks[size_t(track)];
        for (size_t i = 1; i < t.clips.size(); ++i) {
            const Clip &a = t.clips[i - 1], &b = t.clips[i];
            if (b.start != was || a.end() != was || a.camId != ref->camId || b.camId != ref->camId || a.linkId != b.linkId || (a.id != id && b.id != id)) continue;
            const QString left = a.id, right = b.id;
            const int64_t room = p.sourceLength(a) - a.in;
            const int64_t to = std::clamp(frame, std::max(a.start + 1, b.start - b.in), std::min(b.end() - 1, a.start + room));
            Clip *l = p.findClip(left), *r = p.findClip(right);
            l->length = to - l->start; r->in += to - r->start; r->length = r->end() - to; r->start = to;
            fitFades(*l); fitFades(*r);
            return;
        }
    }
    QStringList ids; // the linked clips that begin (or end) together with this one
    for (auto &k : withLinked(p, {id})) if (const Clip *c = p.findClip(k); (edge == Edge::Left ? c->start : c->end()) == was) ids << k;
    int64_t delta = frame - was;
    for (auto &t : p.tracks) {
        if (t.locked) continue;
        for (size_t i = 0; i < t.clips.size(); ++i) {
            const Clip &c = t.clips[i];
            if (!ids.contains(c.id)) continue;
            const int64_t src = p.sourceLength(c);
            const bool endless = src > INT64_MAX / 8;
            if (edge == Edge::Left) {
                const int64_t prev = i ? t.clips[i - 1].end() : 0;
                delta = std::clamp(delta, std::max(prev - c.start, endless ? INT64_MIN / 4 : -c.in), c.length - 1);
            } else {
                const int64_t next = i + 1 < t.clips.size() ? t.clips[i + 1].start : INT64_MAX / 4;
                const int64_t most = std::min(next - c.end(), endless ? INT64_MAX / 8 : src - c.in - c.length);
                delta = std::clamp(delta, 1 - c.length, std::max<int64_t>(0, most));
            }
        }
    }
    for (auto &t : p.tracks) {
        if (t.locked) continue;
        for (auto &c : t.clips) {
            if (!ids.contains(c.id)) continue;
            if (edge == Edge::Left && c.object && c.in + delta < 0) c.object.edit([&](Object3D &o) { o.shiftTime(-(c.in + delta)); }); // the animation stays in place
            if (edge == Edge::Left && c.in + delta < 0) shiftCurves(c, -(c.in + delta));
            if (edge == Edge::Left) { c.start += delta; c.length -= delta; c.in = std::max<int64_t>(0, c.in + delta); }
            else c.length += delta;
            fitFades(c);
        }
    }
}

bool split(Project &p, const QStringList &idsIn, int64_t f)
{
    const auto ids = withLinked(p, idsIn);
    QHash<QString, QString> links;
    bool any = false;
    for (auto &t : p.tracks) {
        if (t.locked) continue;
        for (size_t i = 0; i < t.clips.size(); ++i) {
            Clip &c = t.clips[i];
            if (f <= c.start || f >= c.end() || (!ids.isEmpty() && !ids.contains(c.id))) continue;
            Clip r = tail(c, f);
            if (!c.linkId.isEmpty()) {
                auto &l = links[c.linkId];
                if (l.isEmpty()) l = newId();
                r.linkId = l;
            }
            cutHead(c, f);
            c.motion.out.clear(); r.motion.in.clear(); // the letters do not leave at a cut
            t.clips.insert(t.clips.begin() + long(i) + 1, r);
            any = true;
            break;
        }
    }
    for (auto &t : p.tracks) // what comes after the cut goes with the right-hand part
        for (auto &c : t.clips) if (!t.locked && c.start >= f && links.contains(c.linkId)) c.linkId = links[c.linkId];
    return any;
}

void remove(Project &p, const QStringList &idsIn, bool ripple)
{
    // A piece of a multicam alone: only its picture goes; with ripple, that moment goes, picture and sound.
    QStringList alone, others;
    for (auto &id : idsIn) {
        const bool piece = picked(p, id).size() == 1 && withLinked(p, {id}).size() > 1;
        const auto group = piece ? withLinked(p, {id}) : QStringList();
        (piece && !std::all_of(group.begin(), group.end(), [&](auto &g) { return idsIn.contains(g); }) ? alone : others) << id;
    }
    QStringList ids = withLinked(p, others);
    for (auto &id : alone) {
        const Clip *c = p.findClip(id);
        if (!c || ids.contains(id)) continue;
        ids << id;
        if (!ripple) continue;
        const int64_t a = c->start, b = c->end();
        const QString link = c->linkId;
        for (auto &t : p.tracks) if (!t.video && !t.locked)
            for (int64_t f : {a, b}) for (size_t i = 0; i < t.clips.size(); ++i) {
                Clip &k = t.clips[i];
                if (k.linkId != link || k.start >= f || k.end() <= f) continue;
                const Clip r = tail(k, f);
                cutHead(k, f);
                t.clips.insert(t.clips.begin() + long(i) + 1, r);
                break;
            }
        for (auto &t : p.tracks) if (!t.video) for (auto &k : t.clips) if (k.linkId == link && k.start >= a && k.end() <= b) ids << k.id;
    }
    for (auto &t : p.tracks) {
        if (t.locked) continue;
        int64_t shift = 0;
        std::vector<Clip> out;
        for (auto &c : t.clips) {
            if (ids.contains(c.id)) { if (ripple) shift += c.length; continue; }
            Clip k = c;
            k.start -= shift;
            out.push_back(k);
        }
        t.clips = std::move(out);
    }
}

void setSpeed(Project &p, const QStringList &idsIn, double speed, bool ripple)
{
    speed = std::clamp(speed, kMinSpeed, kMaxSpeed);
    auto moving = [&](const Clip &c) { const auto *m = c.kind == ClipKind::Media ? p.findMedia(c.mediaId) : nullptr; return m && (m->kind == MediaKind::Video || m->kind == MediaKind::Audio); };
    QSet<QString> seen;
    for (auto &id : idsIn) {
        const Clip *ref = p.findClip(id);
        if (!ref || !moving(*ref) || seen.contains(id)) continue;
        const auto group = withLinked(p, {id});
        int64_t from = INT64_MAX, to = 0;
        bool locked = false;
        for (auto &g : group) { int t = -1; const Clip *c = p.findClip(g, &t); seen << g; locked |= p.tracks[size_t(t)].locked; from = std::min(from, c->start); to = std::max(to, c->end()); }
        if (locked || ref->speed == speed) continue;
        const double k = ref->speed / speed;
        auto at = [&](int64_t f) -> int64_t { return from + std::llround(double(f - from) * k); };
        int64_t end = at(to);
        const int64_t shift = end - to;
        if (ripple) {
            for (auto &t : p.tracks) {
                if (t.locked) continue;
                int64_t by = shift; // a clip that began earlier on another track is never covered
                if (by < 0) { int64_t busy = 0, first = INT64_MAX; for (auto &c : t.clips) { if (c.start >= to) first = std::min(first, c.start); else if (!group.contains(c.id)) busy = std::max(busy, c.end()); } if (first < INT64_MAX) by = std::max(by, std::min<int64_t>(0, busy - first)); }
                for (auto &c : t.clips) if (c.start >= to && !group.contains(c.id)) c.start += by;
            }
        } else for (auto &t : p.tracks) {
            if (std::none_of(t.clips.begin(), t.clips.end(), [&](auto &c) { return group.contains(c.id); })) continue;
            for (auto &c : t.clips) if (c.start >= to && !group.contains(c.id)) end = std::min(end, c.start);
        }
        for (auto &t : p.tracks) {
            for (auto &c : t.clips) {
                if (!group.contains(c.id)) continue;
                const int64_t a = at(c.start), b = std::min(end, std::max(a + 1, at(c.end())));
                c.start = a; c.length = b - a;
                c.in = std::llround(double(c.in) * c.speed / speed); c.fadeIn = std::llround(double(c.fadeIn) * k); c.fadeOut = std::llround(double(c.fadeOut) * k);
                stretchCurves(c, c.speed / speed);
                c.speed = speed;
                const int64_t src = p.sourceLength(c); // rounding may ask for one picture too many
                c.in = std::clamp<int64_t>(std::min(c.in, src - c.length), 0, src - 1);
                c.length = std::min(c.length, src - c.in);
            }
            std::erase_if(t.clips, [&](auto &c) { return group.contains(c.id) && c.length < 1; });
            for (auto &c : t.clips) if (group.contains(c.id)) fitFades(c);
        }
    }
}

void unlink(Project &p, const QStringList &idsIn)
{
    for (auto &id : withLinked(p, idsIn)) if (auto *c = p.findClip(id)) c->linkId.clear();
}

void setFade(Project &p, const QString &id, Edge e, int64_t n)
{
    auto *c = p.findClip(id);
    if (!c) return;
    if (e == Edge::Left) c->fadeIn = std::clamp<int64_t>(n, 0, c->length - c->fadeOut);
    else c->fadeOut = std::clamp<int64_t>(n, 0, c->length - c->fadeIn);
}

static bool touches(const Track &t, size_t i) { return i > 0 && t.clips[i - 1].end() == t.clips[i].start; }

void setTransition(Project &p, const QString &id, Edge e, const QString &type, int64_t n)
{
    for (auto &t : p.tracks) {
        if (t.locked) continue;
        for (size_t i = 0; i < t.clips.size(); ++i) {
            if (t.clips[i].id != id) continue;
            if (e == Edge::Right && i + 1 < t.clips.size() && touches(t, i + 1)) { ++i; e = Edge::Left; } // a cut belongs to its right-hand clip
            Clip &c = t.clips[i];
            const Transition tr = type.isEmpty() ? Transition{} : Transition{type, std::max<int64_t>(2, n)};
            if (e == Edge::Left) { c.in_ = tr; if (touches(t, i)) t.clips[i - 1].out_ = {}; }
            else c.out_ = tr;
            return;
        }
    }
}

Span transitionSpan(const Track &t, size_t i, Edge e)
{
    const Clip &c = t.clips[i];
    if (e == Edge::Left) {
        if (c.in_.type.isEmpty()) return {};
        if (!touches(t, i)) return {c.start, std::min(c.in_.length, c.length), false};
        // Half on each side: two transitions of one clip can never overlap.
        const int64_t n = std::min({c.in_.length, c.length, t.clips[i - 1].length});
        return {c.start - n / 2, n, true};
    }
    if (c.out_.type.isEmpty() || (i + 1 < t.clips.size() && touches(t, i + 1))) return {};
    const int64_t n = std::min(c.out_.length, c.length);
    return {c.end() - n, n, false};
}

bool transitionAt(const Track &t, int64_t f, ActiveTransition &a)
{
    for (size_t i = 0; i < t.clips.size(); ++i) {
        if (t.clips[i].start > f + 1000000) break;
        for (Edge e : {Edge::Left, Edge::Right}) {
            const Span s = transitionSpan(t, i, e);
            if (!s.valid() || f < s.start || f >= s.start + s.length) continue;
            const Clip *c = &t.clips[i];
            a = {e == Edge::Left ? (s.cut ? &t.clips[i - 1] : nullptr) : c, e == Edge::Left ? c : nullptr, e == Edge::Left ? c->in_.type : c->out_.type,
                 (double(f - s.start) + 0.5) / double(s.length), s};
            return true;
        }
    }
    return false;
}

void setFormat(Project &p, int w, int h, Rational fps)
{
    p.width = std::clamp(w, 16, kMaxSide) & ~1;
    p.height = std::clamp(h, 16, kMaxSide) & ~1;
    if (fps == p.fps) return;
    const double k = fps.value() / p.fps.value();
    auto conv = [k](int64_t f) { return int64_t(std::llround(double(f) * k)); };
    p.fps = fps;
    for (auto &t : p.tracks) {
        int64_t last = 0;
        for (auto &c : t.clips) { // rounding is monotonic: neighbours stay adjacent
            const int64_t s = std::max(last, conv(c.start)), e = std::max(s + 1, conv(c.end()));
            c.start = s; c.length = last = e; c.length = e - s;
            c.in = conv(c.in); c.fadeIn = conv(c.fadeIn); c.fadeOut = conv(c.fadeOut);
            if (c.object) c.object.edit([&](Object3D &o) { o.stretchTime(k); });
            stretchCurves(c, k);
            const int64_t src = p.sourceLength(c);
            c.in_.length = conv(c.in_.length); c.out_.length = conv(c.out_.length);
            c.in = std::min(c.in, src - 1);
            c.length = std::min(c.length, src - c.in);
            fitFades(c);
        }
    }
}

// ---------------------------------------------------------------- multicam

QString addMulticam(Project &p, const QString &name, std::vector<Angle> angles)
{
    std::erase_if(angles, [&](auto &a) { return !p.findMedia(a.mediaId); });
    if (angles.empty()) return {};
    double first = 1e18;
    for (auto &a : angles) first = std::min(first, a.offset);
    const Angle *sound = nullptr; // the recording that will be heard falls on a whole frame: the pictures are then at most half a frame away
    for (auto &a : angles) if (const auto *m = p.findMedia(a.mediaId); m->hasAudio && (!sound || (m->kind == MediaKind::Audio && p.findMedia(sound->mediaId)->kind != MediaKind::Audio))) sound = &a;
    if (sound) { const double f = (sound->offset - first) * p.fps.value(); first -= (std::ceil(f - 1e-6) - f) / p.fps.value(); }
    for (auto &a : angles) a.offset -= first;
    p.multicams.push_back({newId(), name, std::move(angles)});
    return p.multicams.back().id;
}

int64_t angleIn(const Project &p, const Clip &c, const Angle &a, int64_t f)
{
    const Multicam *m = p.findMulticam(c.camId);
    const Angle *now = m ? m->find(c.mediaId) : nullptr;
    // Rounded one by one: going through ten cameras and back never drifts.
    const double k = p.fps.value() / c.speed;
    const int64_t shift = now ? std::llround(now->offset * k) - std::llround(a.offset * k) : 0;
    return c.in + f - c.start + shift;
}

bool angleAvailable(const Project &p, const Clip &c, const Angle &a, int64_t f)
{
    const MediaItem *m = p.findMedia(a.mediaId);
    const int64_t in = angleIn(p, c, a, f);
    return m && m->kind != MediaKind::Audio && in >= 0 && in < std::max<int64_t>(1, p.toFrames(m->duration / c.speed));
}

static void copyLook(Clip &to, const Clip &from)
{
    to.grade = from.grade; to.fx = from.fx; to.key = from.key; to.mask = from.mask; to.trackers = from.trackers; to.lockId = from.lockId; to.blend = from.blend; to.matte = from.matte;
    to.x = from.x; to.y = from.y; to.scale = from.scale; to.rotation = from.rotation; to.opacity = from.opacity;
}

// Two pieces that show the same thing without a break become one again.
static void joinPieces(const Project &p, Track &t)
{
    for (size_t i = 1; i < t.clips.size();) {
        Clip &a = t.clips[i - 1]; const Clip &b = t.clips[i];
        Clip k = b; k.id = a.id; k.start = a.start; k.length = a.length; k.in = a.in; k.fadeIn = a.fadeIn; k.fadeOut = a.fadeOut; k.in_ = a.in_; k.out_ = a.out_;
        const bool same = !a.camId.isEmpty() && p.findMulticam(a.camId) && a.end() == b.start && a.in + a.length == b.in && b.in_.type.isEmpty() && !a.fadeOut && !b.fadeIn && k == a;
        if (!same) { ++i; continue; }
        a.length += b.length; a.fadeOut = b.fadeOut; a.out_ = b.out_;
        t.clips.erase(t.clips.begin() + long(i));
    }
}

bool setAngle(Project &p, const QString &clipId, const QString &mediaId, int64_t from)
{
    int track = -1;
    const Clip *c = p.findClip(clipId, &track);
    const Multicam *m = c ? p.findMulticam(c->camId) : nullptr;
    const Angle *a = m ? m->find(mediaId) : nullptr;
    if (!a || p.tracks[size_t(track)].locked || c->mediaId == mediaId) return false;
    from = std::clamp(from, c->start, c->end() - 1);
    // This camera may have started later or stopped earlier: keep to what it saw.
    const MediaItem *file = p.findMedia(mediaId);
    const int64_t in = angleIn(p, *c, *a, from), length = std::max<int64_t>(1, p.toFrames(file->duration / c->speed));
    int64_t begin = from, end = std::min(c->end(), from + length - in);
    if (in < 0) { if (from != c->start) return false; begin = from - in; }
    if (file->kind == MediaKind::Audio || begin >= end) return false;
    Clip n = *c;
    n.in = angleIn(p, *c, *a, begin);
    shiftCurves(n, n.in - localFrame(*c, begin)); // the animation belongs to the film, not to the camera
    n.id = begin == c->start ? c->id : newId();
    n.mediaId = mediaId; n.start = begin; n.length = end - begin;
    if (begin != c->start) { n.fadeIn = 0; n.in_ = {}; }
    if (end != c->end()) { n.fadeOut = 0; n.out_ = {}; }
    // Each camera has its own look: take it from the nearest piece that shows it.
    const Clip *twin = nullptr;
    for (auto &t : p.tracks) for (auto &k : t.clips)
        if (k.camId == n.camId && k.mediaId == mediaId && t.video && (!twin || std::abs(k.start - begin) < std::abs(twin->start - begin))) twin = &k;
    copyLook(n, twin ? *twin : Clip());
    const QString link = c->linkId, camId = c->camId;
    auto &t = p.tracks[size_t(track)];
    fitFades(n);
    clearRange(t, n.start, n.end());
    for (auto &k : t.clips) if (k.camId == camId && k.linkId.isEmpty() && k.start == n.end()) k.linkId = link; // the end of the old angle stays in the group
    t.clips.push_back(n);
    sortTrack(t);
    joinPieces(p, t);
    return true;
}

static QStringList placeMulticam(Project &p, const Multicam &m, int64_t at, int nth)
{
    struct Seen { const Angle *a; const MediaItem *f; int64_t from, to; };
    std::vector<Seen> video, sound;
    for (auto &a : m.angles) {
        const MediaItem *f = p.findMedia(a.mediaId);
        if (!f) continue;
        const int64_t s = std::llround(a.offset * p.fps.value()), e = s + std::max<int64_t>(1, p.toFrames(f->duration));
        if (f->kind == MediaKind::Video) video.push_back({&a, f, s, e});
        if (f->hasAudio) sound.push_back({&a, f, s, e});
    }
    if (video.empty()) return {};
    int64_t from = INT64_MAX, to = 0;
    for (auto &v : video) { from = std::min(from, v.from); to = std::max(to, v.to); }
    Clip c;
    c.camId = m.id; c.linkId = newId();
    QStringList ids;
    at = std::max<int64_t>(0, at);
    const QString vt = p.tracks[size_t(freeTrack(p, true, nth))].id;
    auto index = [&p](const QString &id) { for (size_t i = 0; i < p.tracks.size(); ++i) if (p.tracks[i].id == id) return int(i); return 0; };
    for (int64_t f = from; f < to;) { // the first camera in the list that was filming
        size_t i = 0;
        while (i < video.size() && !(video[i].from <= f && video[i].to > f)) ++i;
        int64_t next = i < video.size() ? video[i].to : to;
        for (size_t k = 0; k < std::min(i, video.size()); ++k) if (video[k].from > f) next = std::min(next, video[k].from); // a better one starts
        if (i < video.size()) {
            c.id = newId(); c.mediaId = video[i].a->mediaId; c.start = at + f - from; c.length = next - f; c.in = f - video[i].from;
            ids << c.id;
            place(p, index(vt), c);
        }
        f = next;
    }
    // One sound for the whole edit: a separate recorder if there is one, else the first camera.
    const Seen *best = nullptr;
    for (auto &s : sound) if (!best || (best->f->kind != MediaKind::Audio && s.f->kind == MediaKind::Audio)) best = &s;
    if (best) {
        const int64_t s = std::max(from, best->from), e = std::min(to, best->to);
        if (e > s) {
            c.id = newId(); c.mediaId = best->a->mediaId; c.start = at + s - from; c.length = e - s; c.in = s - best->from;
            ids << c.id;
            place(p, freeTrack(p, false, nth), c);
        }
    }
    return ids;
}

void setMulticamSound(Project &p, const QString &clipId, const QString &mediaId)
{
    const Clip *c = p.findClip(clipId);
    const Multicam *m = c ? p.findMulticam(c->camId) : nullptr;
    const Angle *a = m ? m->find(mediaId) : nullptr;
    const MediaItem *f = a ? p.findMedia(mediaId) : nullptr;
    if (!f || !f->hasAudio) return;
    const QString cam = c->camId, link = c->linkId;
    for (auto &t : p.tracks) {
        if (t.video || t.locked) continue;
        for (auto &k : t.clips) {
            if (k.camId != cam || k.linkId != link || k.mediaId == mediaId) continue;
            const int64_t length = std::max<int64_t>(1, p.toFrames(f->duration / k.speed));
            int64_t in = angleIn(p, k, *a, k.start), start = k.start, end = std::min(k.end(), k.start + length - in);
            if (in < 0) { start -= in; in = 0; }
            if (end <= start) continue;
            k.mediaId = mediaId; k.in = in; k.start = start; k.length = end - start;
            fitFades(k);
        }
    }
}

int spreadLook(Project &p, const QString &clipId)
{
    const Clip *found = p.findClip(clipId);
    if (!found || found->camId.isEmpty()) return 0;
    const Clip c = *found;
    int n = 0;
    for (auto &t : p.tracks) if (t.video && !t.locked)
        for (auto &k : t.clips) if (k.camId == c.camId && k.mediaId == c.mediaId && k.id != c.id) { copyLook(k, c); ++n; }
    return n;
}

void shiftAngle(Project &p, const QString &camId, const QString &mediaId, double seconds)
{
    for (auto &m : p.multicams) {
        if (m.id != camId) continue;
        for (auto &a : m.angles) {
            if (a.mediaId != mediaId) continue;
            const double was = a.offset;
            a.offset += seconds;
            for (auto &t : p.tracks) for (auto &c : t.clips) {
                if (c.camId != camId || c.mediaId != mediaId) continue;
                const double k = p.fps.value() / c.speed;
                const int64_t by = std::llround(a.offset * k) - std::llround(was * k);
                c.in = std::clamp<int64_t>(c.in - by, 0, std::max<int64_t>(0, p.sourceLength(c) - c.length));
            }
        }
    }
}

const Clip *multicamAt(const Project &p, int64_t f)
{
    for (auto &t : p.tracks) if (t.video && !t.muted)
        for (auto &c : t.clips) if (c.start <= f && c.end() > f && p.findMulticam(c.camId)) return &c;
    return nullptr;
}

void removeMedia(Project &p, const QStringList &ids)
{
    for (auto &t : p.tracks) for (auto &c : t.clips) if (c.object && std::any_of(c.object->extras.begin(), c.object->extras.end(), [&](auto &x) { return ids.contains(x.mediaId); }))
        c.object.edit([&](Object3D &o) { std::erase_if(o.extras, [&](auto &x) { return ids.contains(x.mediaId); }); });
    for (auto &t : p.tracks) std::erase_if(t.clips, [&](auto &c) { return c.kind == ClipKind::Media && (ids.contains(c.mediaId) || (!c.camId.isEmpty() && ids.contains(c.camId))); });
    std::erase_if(p.media, [&](auto &m) { return ids.contains(m.id); });
    for (auto &m : p.multicams) std::erase_if(m.angles, [&](auto &a) { return ids.contains(a.mediaId); });
    std::erase_if(p.multicams, [&](auto &m) { return m.angles.empty() || ids.contains(m.id); });
}

int64_t snap(const Project &p, int64_t f, int64_t tol, const QStringList &ignore, int64_t extra, bool *hit)
{
    int64_t best = f, dist = tol + 1;
    auto test = [&](int64_t c) { if (std::abs(c - f) < dist) { dist = std::abs(c - f); best = c; } };
    test(0);
    if (extra >= 0) test(extra);
    for (auto &t : p.tracks)
        for (auto &c : t.clips) if (!ignore.contains(c.id)) { test(c.start); test(c.end()); }
    if (hit) *hit = dist <= tol;
    return best;
}

} // namespace omc::edit
