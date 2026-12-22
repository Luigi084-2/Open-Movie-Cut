// SPDX-License-Identifier: GPL-3.0-or-later
#include "Edit.h"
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

QStringList addMedia(Project &p, const QString &mediaId, int64_t at, int nth)
{
    const MediaItem *found = p.findMedia(mediaId);
    if (!found) return {};
    const MediaItem m = *found;
    Clip c;
    c.mediaId = mediaId;
    c.start = std::max<int64_t>(0, at);
    const bool model = m.kind == MediaKind::Model;
    c.length = m.kind == MediaKind::Image || model ? std::max<int64_t>(1, p.toFrames(5)) : std::max<int64_t>(1, p.toFrames(m.duration));
    if (m.kind == MediaKind::Video && m.hasAudio) c.linkId = newId();
    if (model) {
        Object3D o;
        o.zUp = QFileInfo(m.path).suffix().toLower() != "obj";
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

QString addTitle(Project &p, const QString &text, int64_t at, int64_t length, int nth)
{
    Clip c;
    c.id = newId(); c.kind = ClipKind::Title; c.text = text;
    c.start = at; c.length = std::max<int64_t>(1, length);
    place(p, freeTrack(p, true, nth), c);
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
    const auto ids = withLinked(p, {id});
    int64_t delta = frame - (edge == Edge::Left ? ref->start : ref->end());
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
            t.clips.insert(t.clips.begin() + long(i) + 1, r);
            any = true;
            break;
        }
    }
    return any;
}

void remove(Project &p, const QStringList &idsIn, bool ripple)
{
    const auto ids = withLinked(p, idsIn);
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
            const int64_t src = p.sourceLength(c);
            c.in_.length = conv(c.in_.length); c.out_.length = conv(c.out_.length);
            c.in = std::min(c.in, src - 1);
            c.length = std::min(c.length, src - c.in);
            fitFades(c);
        }
    }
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
