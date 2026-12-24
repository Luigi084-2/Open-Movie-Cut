// SPDX-License-Identifier: GPL-3.0-or-later
#include "FrameRenderer.h"
#include "FrameGen.h"
#include "Layout.h"
#include "ParticleRenderer.h"
#include "core/Curves.h"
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
#include <thread>

namespace omc {

FrameRenderer::FrameRenderer(std::unique_ptr<Compositor> c) : m_comp(std::move(c))
{
    m_pool.setMaxThreadCount(std::max(4, int(std::thread::hardware_concurrency())));
}

FrameRenderer::~FrameRenderer() { m_pool.waitForDone(); }

QImage renderTitle(const Clip &c, QSize frame)
{
    QFont f(c.font.isEmpty() ? QStringLiteral("Sans Serif") : c.font);
    f.setPixelSize(std::max(4, int(std::lround(c.textSize * frame.height()))));
    f.setBold(c.bold);
    const QFontMetricsF fm(f);
    const auto lines = c.text.split('\n');
    double w = 1;
    for (auto &l : lines) w = std::max(w, fm.horizontalAdvance(l));
    const double pad = fm.height() * 0.35, lh = fm.lineSpacing();
    QImage im(int(std::ceil(w + pad * 2)), int(std::ceil(lh * double(lines.size()) + pad * 2)), QImage::Format_RGBA8888_Premultiplied);
    if (im.isNull()) return im;
    im.fill(Qt::transparent);
    QPainterPath path;
    for (int i = 0; i < lines.size(); ++i)
        path.addText(pad + (w - fm.horizontalAdvance(lines[i])) / 2, pad + fm.ascent() + lh * i, f, lines[i]);
    QPainter p(&im);
    p.setRenderHint(QPainter::Antialiasing);
    if (c.shadow) {
        const double o = fm.height() * 0.035;
        p.setPen(QPen(QColor(0, 0, 0, 40), o * 3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(QColor(0, 0, 0, 130));
        p.drawPath(path.translated(o, o * 1.4));
    }
    p.fillPath(path, c.color);
    return im;
}

FrameRenderer::Dec *FrameRenderer::acquire(const QString &path, double t)
{
    // Prefer the decoder already sitting just before t: no seek needed.
    Dec *best = nullptr, *idle = nullptr;
    int same = 0;
    for (auto &d : m_decoders) {
        if (d->path != path) continue;
        ++same;
        if (d->busy) continue;
        const double pos = d->dec->position();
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

QImage FrameRenderer::compose(QSize out, const std::vector<Item> &items, const Finish &f)
{
    if (std::none_of(items.begin(), items.end(), [](auto &i) { return i.adjust; })) return m_comp->compose(out, items, f);
    // An effect layer works on the finished picture of what is below it.
    std::vector<Item> list;
    for (auto &i : items) {
        if (!i.adjust) { list.push_back(i); continue; }
        if (list.empty()) continue;
        const QImage below = m_comp->compose(out, list, {true, nullptr});
        if (below.isNull()) return {};
        list.clear();
        Item k = i;
        k.adjust = false;
        k.a.image = below;
        addSoft(k.a);
        if (k.a.opacity < 1) { Item &u = list.emplace_back(); u.a.image = below; }
        list.push_back(std::move(k));
    }
    return m_comp->compose(out, list, f);
}

std::vector<Item> FrameRenderer::gather(const Project &p, int64_t frame, QSize out)
{
    struct Job { const Clip *source, *clip; const MediaItem *media; Layer *target; Dec *dec = nullptr; double t = 0; QString key; QImage image; std::shared_ptr<const Mesh> mesh = {}; bool deep = false; QImage after = {}; double part = 0; };
    std::vector<Item> items;
    std::vector<Job> jobs;
    std::deque<Clip> live; // animated clips, as they are at this frame
    m_sawObjects = m_sawDrawn = false;
    items.reserve(p.tracks.size() * 2 + 2); // jobs point into it
    auto add = [&](const Clip *source, Layer &l, double part = 1) {
        if (!source) return;
        const Clip *c = source;
        if (!c->curves.empty()) c = &live.emplace_back(clipAt(*source, double(std::clamp(frame, c->start, c->end() - 1))));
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
    auto adjust = [&](const Clip *c, double part) { Item &i = items.emplace_back(); i.adjust = true; i.a.opacity = 0; add(c, i.a, part); };
    for (auto t = p.tracks.rbegin(); t != p.tracks.rend(); ++t) { // bottom track first
        if (!t->video || t->muted) continue;
        edit::ActiveTransition tr;
        if (edit::transitionAt(*t, frame, tr)) {
            const auto is = [](const Clip *c) { return c && c->kind == ClipKind::Adjust; };
            if (is(tr.from) || is(tr.to)) { // no picture to move around: one fades into the other
                for (const Clip *c : {tr.from, tr.to}) if (c) { const double part = c == tr.from ? 1 - tr.progress : tr.progress; if (is(c)) adjust(c, part); else add(c, items.emplace_back().a, part); }
                continue;
            }
            const auto *d = findTransition(tr.type);
            Item &i = items.emplace_back();
            i.transition = d ? d->shader : 0;
            i.progress = float(tr.progress); i.dx = d ? float(d->dx) : 0; i.dy = d ? float(d->dy) : 0;
            add(tr.from, i.a); add(tr.to, i.b);
            continue;
        }
        for (auto &c : t->clips) if (frame >= c.start && frame < c.end()) { if (c.kind == ClipKind::Adjust) adjust(&c, 1); else add(&c, items.emplace_back().a); break; }
    }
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
        // Zoomed-in clips are decoded larger to stay sharp.
        const QSize want = (QSizeF(out) * largestScale(*j.source)).toSize().expandedTo({16, 16});
        if (!j.media) {
            j.key = QString("t|%1|%2|%3|%4|%5%6|%7").arg(c.text, c.font).arg(titleSize(*j.source)).arg(c.color.rgba()).arg(c.bold).arg(c.shadow).arg(out.height());
        } else if (j.media->kind == MediaKind::Image) {
            j.key = QString("i|%1|%2").arg(j.media->path).arg(std::max(want.width(), want.height()));
        }
        if (!j.key.isEmpty()) {
            if (auto it = m_stills.constFind(j.key); it != m_stills.constEnd()) { j.image = *it; continue; }
            m_pool.start([&j, want, out] {
                if (j.media) j.image = loadStill(j.media->path, std::max(want.width(), want.height()));
                else { Clip c = *j.clip; c.textSize = titleSize(*j.source); j.image = renderTitle(c, out); }
            });
            continue;
        }
        j.t = j.media->fileTime(sourceSeconds(p, c, frame));
        // 8 bits are enough, and faster, for pictures shown as they are.
        j.deep = m_deep || p.hdr || !c.grade.neutral() || j.media->colour != "rec709";
        const QString proxy = m_useProxies ? Proxies::find(j.media->path) : QString();
        j.dec = acquire(proxy.isEmpty() ? j.media->path : proxy, std::max(0.0, j.t));
        // Pictures are only missing when the file has a rhythm of its own.
        const double ratio = j.media->fps.value() * c.speed / p.fps.value();
        const bool pair = c.fill != Fill::Repeat && std::abs(ratio - std::round(ratio)) > 0.002 * ratio;
        m_pool.start([&j, want, pair] {
            if (!j.dec->dec) j.dec->dec = std::make_unique<VideoDecoder>(j.dec->path);
            j.image = pair ? j.dec->dec->pairAt(std::max(0.0, j.t), want, j.deep, j.after, j.part) : j.dec->dec->frameAt(std::max(0.0, j.t), want, j.deep);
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
            addSoft(*j.target);
            continue;
        }
        if (j.media && j.media->kind == MediaKind::Model) j.image = object(p, *j.clip, frame, out);
        if (!j.after.isNull()) j.image = between(j.image, j.after, j.part, j.clip->fill);
        if (j.dec) j.dec->busy = false;
        else if (j.media && j.media->kind == MediaKind::Model) { if (j.mesh) m_meshes[j.media->path] = j.mesh; }
        else if (!j.image.isNull()) m_stills.insert(j.key, j.image);
        if (j.image.isNull()) continue;
        const Clip &c = *j.clip;
        Layer &l = *j.target;
        l.image = std::move(j.image);
        const bool title = c.kind == ClipKind::Title;
        if (title && (c.fx.blur > 0 || c.fx.glow > 0)) { // room around the letters for the blur
            const int pad = int(out.height() * (.05 + c.fx.blur * c.fx.blur * .25));
            QImage big(l.image.size() + QSize(pad, pad) * 2, l.image.format());
            big.fill(Qt::transparent);
            { QPainter q(&big); q.drawImage(pad, pad, l.image); }
            l.image = big;
        }
        if (!c.object) l.toOutput = placement(p, *j.source, l.image.size(), out, frame);
        l.lut = loadLut(c.grade.lut);
        l.input = inputLut(j.media && j.media->kind != MediaKind::Model ? j.media->colour : QStringLiteral("rec709"), p.hdr);
        l.params = effectParams(p, c, l.image.size(), frame, lutSize(l.lut.get()), bool(l.input), title ? out.height() : 0);
        l.fx = c.fx;
        addSoft(l, title ? out.height() : 0);
    }
    std::erase_if(items, [](const Item &i) { if (i.adjust) return i.a.opacity <= 0; return i.a.image.isNull() && i.b.image.isNull(); });
    return items;
}

} // namespace omc
