// SPDX-License-Identifier: GPL-3.0-or-later
#include "FrameRenderer.h"
#include "FrameGen.h"
#include "Layout.h"
#include "ParticleRenderer.h"
#include "core/Curves.h"
#include "core/Retime.h"
#include "core/Edit.h"
#include "media/Proxies.h"
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QFontDatabase>
#include <QJsonDocument>
#include <QPainter>
#include <QPainterPath>
#include <algorithm>
#include <cmath>
#include <deque>
#include <functional>
#include <thread>
#include <utility>

namespace omc {

FrameRenderer::FrameRenderer(std::shared_ptr<Compositor> c) : m_comp(std::move(c))
{
    m_pool.setMaxThreadCount(std::max(4, int(std::thread::hardware_concurrency())));
}

FrameRenderer::~FrameRenderer() { m_pool.waitForDone(); }

QImage FrameRenderer::nested(const Project &p, const Clip &c, const MediaItem &m, double seconds, QSize out)
{
    if (m_depth >= 8) return {};
    if (!m_nestComp) m_nestComp = Compositor::create();
    auto &n = m_nested[c.id];
    if (!n.renderer) { n.renderer = std::make_unique<FrameRenderer>(m_nestComp); n.renderer->m_nestComp = m_nestComp; n.renderer->m_depth = m_depth + 1; }
    n.used = ++m_tick;
    auto &r = *n.renderer;
    r.m_deep = m_deep; r.m_useProxies = m_useProxies; r.m_quality = m_quality; r.m_cancel = m_cancel;
    Project q = p;
    q.tracks = *m.nest;
    const int64_t f = std::max<int64_t>(0, int64_t(std::floor(seconds * p.fps.value() + 1e-3)));
    const QImage im = r.compose(out, r.gather(q, f, out), {true, nullptr});
    m_sawObjects |= r.m_sawObjects; m_sawDrawn |= r.m_sawDrawn;
    while (m_nested.size() > 6) m_nested.erase(std::min_element(m_nested.begin(), m_nested.end(), [](auto &a, auto &b) { return a.second.used < b.second.used; }));
    return im;
}

FrameRenderer::Dec *FrameRenderer::acquire(const QString &path, double t, bool backwards)
{
    // Prefer the decoder already sitting just before t: no seek needed.
    Dec *best = nullptr, *idle = nullptr;
    int same = 0;
    for (auto &d : m_decoders) {
        if (d->path != path) continue;
        ++same;
        if (d->busy) continue;
        const double pos = d->dec->position();
        if (backwards) { // the one that keeps this moment, or stands just after it
            if (d->dec->holds(t) || (!best && pos >= t - 0.1 && pos - t < 6)) best = d.get();
            if (!idle || d->used < idle->used) idle = d.get();
            continue;
        }
        if (pos <= t + 0.01 && t - pos < 1.5 && (!best || pos > best->dec->position())) best = d.get();
        if (!idle || d->used < idle->used) idle = d.get();
    }
    if (!best && same >= 3) best = idle;
    if (!best) {
        while (m_decoders.size() >= 12) {
            auto it = m_decoders.end();
            for (auto i = m_decoders.begin(); i != m_decoders.end(); ++i)
                if (!(*i)->busy && (it == m_decoders.end() || (*i)->used < (*it)->used)) it = i;
            if (it == m_decoders.end()) break;
            m_decoders.erase(it);
        }
        m_decoders.push_back(std::make_unique<Dec>());
        best = m_decoders.back().get();
        best->path = path; // the file itself is opened by the worker
    }
    best->busy = true;
    best->used = ++m_tick;
    return best;
}

QImage FrameRenderer::object(const Project &p, const Clip &c, int64_t frame, QSize out)
{
    if (!c.object) return {};
    // Everything the picture depends on.
    const Object3D &o = *c.object;
    const View3D v = View3D::make(p, c, out, double(frame));
    const Meshes all = sceneMeshes(p, c, double(frame)); // the files are in memory, a pose already used too
    QByteArray b = QJsonDocument(toJson(o)).toJson(QJsonDocument::Compact);
    auto add = [&](const void *d, size_t n) { b.append(static_cast<const char *>(d), qsizetype(n)); };
    if (sceneMoves(c, all)) { const double t = double(c.in + frame - c.start); add(&t, sizeof t); }
    const double m[8] = {v.toFrame.m11(), v.toFrame.m12(), v.toFrame.m21(), v.toFrame.m22(), v.toFrame.dx(), v.toFrame.dy(), double(out.width()), double(out.height())};
    add(m, sizeof m);
    for (auto &x : all) { const void *id = x.get(); add(&id, sizeof id); }
    const QString key = QString::fromLatin1(QCryptographicHash::hash(b, QCryptographicHash::Sha1).toHex());
    Quality q = m_quality;
    if (q == Quality::Draft && m_draftMs < 6) q = Quality::Preview; // a fast card: fine right away
    for (auto &s : m_shots) if (s.key == key && s.quality >= q) return s.image;
    if (!m_3d) m_3d = std::make_unique<Renderer3D>(m_comp->name().startsWith("Vulkan"));
    QElapsedTimer clock;
    clock.start();
    const QImage im = m_3d->render(p, c, all, frame, out, q, m_cancel);
    if (im.isNull()) return im;
    const double ms = double(clock.nsecsElapsed()) / 1e6;
    m_draftMs = q == Quality::Draft ? m_draftMs * 0.6 + ms * 0.4 : q == Quality::Preview && ms > 30 ? 1000 : m_draftMs;
    std::erase_if(m_shots, [&](const Shot &s) { return s.key == key; });
    if (m_shots.size() >= 4) m_shots.erase(m_shots.begin());
    m_shots.push_back({key, q, im});
    return im;
}

QImage FrameRenderer::between(const QImage &a, const QImage &b, double part, Fill fill)
{
    if (part > 0.96) return b;
    auto net = fill == Fill::Generate ? FrameGen::shared() : nullptr;
    if (net && m_quality == Quality::Draft && !net->fast()) { net.reset(); m_sawDrawn = true; } // playing without a graphics card: a plain mix keeps up
    const int how = net ? 1 + int(m_quality) : 0;
    for (auto &d : m_drawn) if (d.a == a.cacheKey() && d.b == b.cacheKey() && d.part == part && d.how == how) { d.used = ++m_tick; return d.image; }
    const QImage im = net ? net->between(a, b, part, m_quality == Quality::Draft ? 640 : m_quality == Quality::Preview ? 1280 : 1920, m_quality != Quality::Draft) : mixPictures(a, b, part);
    if (net && m_quality == Quality::Draft) m_sawDrawn = true;
    if (m_drawn.size() >= 4) m_drawn.erase(std::min_element(m_drawn.begin(), m_drawn.end(), [](auto &x, auto &y) { return x.used < y.used; }));
    m_drawn.push_back({a.cacheKey(), b.cacheKey(), part, how, im, ++m_tick});
    return im;
}

// Several items as one picture, to be cut out or to cut another one out.
Layer FrameRenderer::flat(QSize out, const std::vector<Item> &v)
{
    if (v.size() == 1 && v[0].transition < 0 && !v[0].adjust && !v[0].matte) return v[0].a;
    Layer l;
    if (std::any_of(v.begin(), v.end(), [](auto &i) { return !i.a.image.isNull() || !i.b.image.isNull(); })) l.image = compose(out, v, {true, nullptr});
    return l;
}

QImage FrameRenderer::compose(QSize out, const std::vector<Item> &items, const Finish &f)
{
    if (std::none_of(items.begin(), items.end(), [](auto &i) { return i.adjust || i.matte; })) return m_comp->compose(out, items, f);
    std::vector<Item> list;
    for (auto &i : items) {
        Item k = i;
        if (i.adjust) { // an effect layer works on the finished picture of what is below it
            if (list.empty()) continue;
            const QImage below = m_comp->compose(out, list, {true, nullptr});
            if (below.isNull()) return {};
            list.clear();
            k.adjust = false;
            k.a.image = below;
            addSoft(k.a);
            if (k.a.opacity < 1 || k.blend || k.matte) { Item &u = list.emplace_back(); u.a.image = below; }
        }
        if (k.matte) {
            Item cut;
            cut.transition = 89 + k.matte; cut.blend = k.blend;
            if (k.by) cut.b = flat(out, *k.by);
            k.matte = 0; k.blend = 0; k.by.reset();
            cut.a = flat(out, {k});
            k = std::move(cut);
        }
        list.push_back(std::move(k));
    }
    return m_comp->compose(out, list, f);
}

std::vector<Item> FrameRenderer::gather(const Project &p, int64_t frame, QSize out)
{
    struct Job { const Clip *source, *clip; const MediaItem *media; Layer *target; Dec *dec = nullptr; double t = 0; QString key; QImage image; std::shared_ptr<const Mesh> mesh = {}; bool deep = false; QImage after = {}; double part = 0; bool keep = true; double since = 0, left = 0, time = 0; };
    std::vector<Item> items;
    std::vector<Job> jobs;
    std::deque<Clip> live; // animated clips, as they are at this frame
    m_sawObjects = m_sawDrawn = false;
    bool stencil = false; // a shadow would let a ghost of the picture through
    items.reserve(p.tracks.size() * 2 + 2); // jobs point into it
    auto add = [&](const Clip *source, Layer &l, double part = 1) {
        if (!source) return;
        const Clip *c = source;
        if (!c->curves.empty()) c = &live.emplace_back(clipAt(*source, double(std::clamp(frame, c->start, c->end() - 1))));
        if (stencil && ((c->kind == ClipKind::Title && c->shadow) || (c->shape && c->shape->shadow))) {
            Clip &k = live.emplace_back(*c);
            k.shadow = false; if (k.shape) k.shape.edit([](Shape &s) { s.shadow = false; });
            c = &k;
        }
        const auto *m = c->kind == ClipKind::Media ? p.findMedia(c->mediaId) : nullptr;
        if (c->kind == ClipKind::Media && (!m || m->kind == MediaKind::Audio)) return;
        // Half a frame in, so a one-frame fade is neither 0 nor 1. A transition may
        // reach beyond the clip: the picture is then the one of its first or last frame.
        const double at = double(std::clamp(frame, c->start, c->end() - 1)) + 0.5;
        if (c->kind != ClipKind::Particles && followedOut(p, *c, std::clamp(frame, c->start, c->end() - 1))) return;
        const double op = part * c->opacity * ((c->fadeIn || c->fadeOut) ? c->fadeGain(at) : 1.0);
        if (op <= 0) return;
        l.opacity = float(op);
        if (c->kind == ClipKind::Adjust) {
            l.toOutput = placement(p, *c, QSizeF(out), out, frame);
            l.lut = loadLut(c->grade.lut);
            l.params = effectParams(p, *c, QSizeF(out), frame, lutSize(l.lut.get()), false);
            l.fx = c->fx;
            return;
        }
        jobs.push_back({source, c, m, &l});
    };
    auto adjust = [&](std::vector<Item> &to, const Clip *c, double part) { Item &i = to.emplace_back(); i.adjust = true; i.a.opacity = 0; add(c, i.a, part); };
    // The clip on the next track above cuts this one out, and is not shown itself.
    std::vector<char> hidden(p.tracks.size(), 0);
    std::function<void(size_t, std::vector<Item> &)> put = [&](size_t n, std::vector<Item> &to) {
        const Track &t = p.tracks[n];
        const size_t first = to.size();
        const Clip *lead = nullptr; // the one that decides how the track is mixed
        edit::ActiveTransition tr;
        if (edit::transitionAt(t, frame, tr)) {
            const auto is = [](const Clip *c) { return c && c->kind == ClipKind::Adjust; };
            lead = tr.to && (!tr.from || tr.progress >= .5) ? tr.to : tr.from;
            if (is(tr.from) || is(tr.to)) { // no picture to move around: one fades into the other
                for (const Clip *c : {tr.from, tr.to}) if (c) { const double part = c == tr.from ? 1 - tr.progress : tr.progress; if (is(c)) adjust(to, c, part); else add(c, to.emplace_back().a, part); }
            } else {
                const auto *d = findTransition(tr.type);
                Item &i = to.emplace_back();
                i.transition = d ? d->shader : 0;
                i.progress = float(tr.progress); i.dx = d ? float(d->dx) : 0; i.dy = d ? float(d->dy) : 0;
                add(tr.from, i.a); add(tr.to, i.b);
            }
        } else for (auto &c : t.clips) if (frame >= c.start && frame < c.end()) { lead = &c; if (c.kind == ClipKind::Adjust) adjust(to, &c, 1); else add(&c, to.emplace_back().a); break; }
        if (!lead) return;
        std::shared_ptr<std::vector<Item>> by;
        if (lead->matte != Matte::None) {
            size_t up = n;
            while (up-- > 0) if (p.tracks[up].video) break;
            if (up < n) {
                bool cuts = false;
                for (auto &c : p.tracks[up].clips) cuts |= frame >= c.start && frame < c.end() && c.kind != ClipKind::Adjust;
                if (cuts) { hidden[up] = 1; by = std::make_shared<std::vector<Item>>(); by->reserve(4); const bool before = std::exchange(stencil, true); put(up, *by); stencil = before; for (auto &i : *by) i.blend = 0; }
            }
        }
        for (size_t i = first; i < to.size(); ++i) { to[i].blend = int(lead->blend); if (by) { to[i].matte = int(lead->matte); to[i].by = by; } }
    };
    for (size_t n = p.tracks.size(); n-- > 0;) if (p.tracks[n].video && !p.tracks[n].muted && !hidden[n]) put(n, items); // bottom track first
    for (auto &j : jobs) {
        const Clip &c = *j.clip;
        if (j.media && j.media->kind == MediaKind::Model) {
            m_sawObjects = true;
            m_pool.start([&j] { j.mesh = loadMesh(j.media->path); });
            if (c.object) {
                for (auto &x : c.object->extras) if (const auto *f = p.findMedia(x.mediaId); f && f->kind == MediaKind::Model) m_pool.start([path = f->path] { loadMesh(path); });
                for (int i = 0; i < c.object->actors(); ++i) for (auto &a : c.object->actor(i).acts) if (!a.file.isEmpty()) m_pool.start([path = a.file] { loadMotion(path); });
            }
            continue;
        }
        if (c.kind == ClipKind::Particles) continue;
        if (j.media && j.media->kind == MediaKind::Nest) {
            const double zoom = std::clamp(largestScale(*j.source), 0.1, 2.0);
            j.image = nested(p, *j.source, *j.media, std::max(0.0, sourceSeconds(p, c, frame)), QSize(std::max(16, int(out.width() * zoom)), std::max(16, int(out.height() * zoom))));
            continue;
        }
        // Zoomed-in clips are decoded larger to stay sharp.
        const QSize want = (QSizeF(out) * largestScale(*j.source)).toSize().expandedTo({16, 16});
        if (!j.media) {
            for (auto *k : {"tracking", "leading", "outline"}) j.keep &= !c.curves.count(k);
            for (auto &[k, v] : j.source->curves) j.keep &= !(c.kind == ClipKind::Shape && (k == "scale" || (k.startsWith('s') && k.size() > 1 && k[1].isUpper())));
            if (c.kind == ClipKind::Shape) j.key = QString("s|%1|%2|%3").arg(QString::fromUtf8(QJsonDocument(toJson(*c.shape)).toJson(QJsonDocument::Compact))).arg(c.scale).arg(out.height());
            else {
                const int64_t at = std::clamp(frame, c.start, c.end() - 1);
                j.since = p.toSeconds(at - c.start); j.left = p.toSeconds(c.end() - at); j.time = p.toSeconds(c.in + at - c.start);
                j.keep &= titleAtRest(c, j.since, j.left);
                j.key = QString("t|%1|%2|%3|%4|%5%6|%7").arg(c.text, c.font).arg(titleSize(*j.source)).arg(c.color.rgba()).arg(c.bold).arg(c.shadow).arg(out.height());
                if (!(c.style == TextStyle())) j.key += QString::fromUtf8(QJsonDocument(toJson(c.style)).toJson(QJsonDocument::Compact));
                if (c.motion.any()) j.key += QString("|%1%2%3").arg(c.motion.in, c.motion.out, c.motion.loop) + QString::number(c.motion.by); // room for the movement
            }
        } else if (j.media->kind == MediaKind::Image) {
            j.key = QString("i|%1|%2").arg(j.media->path).arg(std::max(want.width(), want.height()));
        }
        if (!j.key.isEmpty()) {
            if (auto it = j.keep ? m_stills.constFind(j.key) : m_stills.constEnd(); it != m_stills.constEnd()) { j.image = *it; continue; }
            m_pool.start([&j, want, out] {
                if (j.media) j.image = loadStill(j.media->path, std::max(want.width(), want.height()));
                else if (j.clip->shape) j.image = renderShape(*j.clip, out);
                else { Clip c = *j.clip; c.textSize = titleSize(*j.source); j.image = renderTitle(c, out, j.since, j.left, j.time); }
            });
            continue;
        }
        j.t = j.media->fileTime(sourceSeconds(p, c, frame));
        // 8 bits are enough, and faster, for pictures shown as they are.
        j.deep = m_deep || p.hdr || !c.grade.neutral() || j.media->colour != "rec709";
        const QString proxy = m_useProxies ? Proxies::find(j.media->path) : QString();
        const bool back = c.mirror >= 0;
        j.dec = acquire(proxy.isEmpty() ? j.media->path : proxy, std::max(0.0, j.t), back);
        // Pictures are only missing when the file has a rhythm of its own.
        const double ratio = j.media->fps.value() * c.speed * (c.ramp.empty() ? 1 : Retime(c).rate(double(c.in + frame - c.start))) / p.fps.value();
        const bool pair = c.fill != Fill::Repeat && c.still < 0 && std::abs(ratio - std::round(ratio)) > 0.002 * ratio;
        m_pool.start([&j, want, pair, back] {
            if (!j.dec->dec) j.dec->dec = std::make_unique<VideoDecoder>(j.dec->path);
            if (back) { j.image = j.dec->dec->backwardsAt(std::max(0.0, j.t), want, j.deep, j.after, j.part); if (!pair) j.after = {}; }
            else j.image = pair ? j.dec->dec->pairAt(std::max(0.0, j.t), want, j.deep, j.after, j.part) : j.dec->dec->frameAt(std::max(0.0, j.t), want, j.deep);
        });
    }
    m_pool.waitForDone();
    if (m_stills.size() > 48) m_stills.clear();
    for (auto &j : jobs) {
        if (j.clip->kind == ClipKind::Particles) {
            const bool half = m_quality == Quality::Draft && out.height() > 800;
            const QSize size = half ? out / 2 : out;
            j.target->image = renderParticles(p, *j.source, frame, size, m_deep || p.hdr);
            j.target->toOutput = half ? QTransform::fromScale(double(out.width()) / size.width(), double(out.height()) / size.height()) : QTransform();
            j.target->input = inputLut(QStringLiteral("rec709"), p.hdr);
            j.target->lut = loadLut(j.clip->grade.lut); j.target->fx = j.clip->fx;
            j.target->params = effectParams(p, *j.clip, j.target->image.size(), frame, lutSize(j.target->lut.get()), bool(j.target->input));
            if (m_quality == Quality::Final && !j.target->params.empty()) j.target->params[494] = 0;
            addSoft(*j.target);
            continue;
        }
        if (j.media && j.media->kind == MediaKind::Model) j.image = object(p, *j.clip, frame, out);
        if (!j.after.isNull()) j.image = between(j.image, j.after, j.part, j.clip->fill);
        if (j.media && j.media->kind == MediaKind::Nest) {}
        else if (j.dec) j.dec->busy = false;
        else if (j.media && j.media->kind == MediaKind::Model) { if (j.mesh) m_meshes[j.media->path] = j.mesh; }
        else if (!j.image.isNull() && j.keep) m_stills.insert(j.key, j.image);
        if (j.image.isNull()) continue;
        const Clip &c = *j.clip;
        Layer &l = *j.target;
        l.image = std::move(j.image);
        const bool title = c.kind == ClipKind::Title || c.shape; // drawn at the size of the screen
        if (title && (c.fx.blur > 0 || c.fx.glow > 0)) { // room around the letters for the blur
            const int pad = int(out.height() * (.05 + c.fx.blur * c.fx.blur * .25));
            QImage big(l.image.size() + QSize(pad, pad) * 2, l.image.format());
            big.fill(Qt::transparent);
            { QPainter q(&big); q.drawImage(pad, pad, l.image); }
            l.image = big;
        }
        if (!c.object) l.toOutput = placement(p, *j.source, l.image.size(), out, frame);
        l.lut = loadLut(c.grade.lut);
        l.input = j.media && j.media->nest ? nullptr : inputLut(j.media && j.media->kind != MediaKind::Model ? j.media->colour : QStringLiteral("rec709"), p.hdr);
        l.params = effectParams(p, c, l.image.size(), frame, lutSize(l.lut.get()), bool(l.input), title ? out.height() : 0);
        l.fx = c.fx;
        if (m_quality == Quality::Final && !l.params.empty()) l.params[494] = 0; // never in the film
        addSoft(l, title ? out.height() : 0);
    }
    std::erase_if(items, [](const Item &i) { if (i.adjust) return i.a.opacity <= 0; return i.a.image.isNull() && i.b.image.isNull(); });
    for (auto &i : items) if (i.by) std::erase_if(*i.by, [](const Item &k) { return k.a.image.isNull() && k.b.image.isNull(); });
    return items;
}

} // namespace omc
