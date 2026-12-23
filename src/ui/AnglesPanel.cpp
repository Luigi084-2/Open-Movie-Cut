// SPDX-License-Identifier: GPL-3.0-or-later
#include "AnglesPanel.h"
#include "Theme.h"
#include "core/Edit.h"
#include "media/Media.h"
#include "media/Proxies.h"
#include "render/ColourSpace.h"
#include <QContextMenuEvent>
#include <QMenu>
#include <QPainter>
#include <cmath>
#include <future>

namespace omc {

AnglesPanel::AnglesPanel(Document *d, QWidget *parent) : QWidget(parent), m_doc(d), m_thread([this] { work(); })
{
    setMinimumSize(170, 120);
    setMouseTracking(true);
    connect(d, &Document::changed, this, &AnglesPanel::refresh);
}

AnglesPanel::~AnglesPanel()
{
    { std::lock_guard l(m_mutex); m_quit = true; }
    m_cv.notify_all();
    m_thread.join();
}

void AnglesPanel::setFrame(qint64 f) { if (f != m_frame) { m_frame = f; if (isVisible()) refresh(); } }

int AnglesPanel::pictures() const { int n = 0; for (auto &t : m_tiles) n += m_images.count(t.mediaId) && !m_images.at(t.mediaId).isNull(); return n; }

void AnglesPanel::refresh()
{
    if (!isVisible()) return;
    const auto &p = m_doc->project();
    m_tiles.clear();
    if (const Clip *c = edit::multicamAt(p, m_frame)) {
        const Multicam *m = p.findMulticam(c->camId);
        QString heard;
        for (auto &t : p.tracks) if (!t.video) for (auto &k : t.clips) if (k.linkId == c->linkId && k.camId == c->camId) heard = k.mediaId;
        for (auto &a : m->angles) {
            const MediaItem *f = p.findMedia(a.mediaId);
            if (!f || f->kind == MediaKind::Audio) continue;
            const int64_t in = edit::angleIn(p, *c, a, m_frame);
            m_tiles.push_back({a.mediaId, f->path, f->colour, f->name(), f->fileTime(p.toSeconds(std::max<int64_t>(0, in)) + 0.25 / p.fps.value()),
                               edit::angleAvailable(p, *c, a, m_frame), a.mediaId == c->mediaId, a.mediaId == heard});
        }
    }
    std::erase_if(m_images, [&](auto &i) { return std::none_of(m_tiles.begin(), m_tiles.end(), [&](auto &t) { return t.mediaId == i.first; }); });
    {
        std::lock_guard l(m_mutex); // only the latest request counts: a slow disk skips pictures, never lags
        m_request = std::make_unique<Request>(Request{m_tiles, m_tiles.empty() ? QSize() : tile(0).size() * devicePixelRatioF()});
    }
    m_cv.notify_all();
    update();
}

void AnglesPanel::work()
{
    for (;;) {
        std::unique_ptr<Request> r;
        {
            std::unique_lock l(m_mutex);
            m_cv.wait(l, [&] { return m_quit || m_request; });
            if (m_quit) break;
            r = std::move(m_request);
        }
        std::erase_if(m_decoders, [&](auto &d) { return std::none_of(r->tiles.begin(), r->tiles.end(), [&](auto &t) { return t.path == d.first; }); });
        std::vector<std::future<QImage>> jobs;
        for (auto &t : r->tiles) {
            auto &d = m_decoders[t.path];
            jobs.push_back(std::async(std::launch::async, [&t, &d, size = r->size] {
                if (!t.filming) return QImage();
                if (!d) { const QString light = Proxies::find(t.path); d = std::make_unique<VideoDecoder>(light.isEmpty() ? t.path : light, 2); }
                QImage im = d->valid() ? d->frameAt(std::max(0.0, t.t), size.expandedTo({64, 36})) : QImage();
                if (!im.isNull()) if (const auto table = inputLut(t.colour, false)) im = applyLut(im, *table);
                return im;
            }));
        }
        std::map<QString, QImage> done;
        for (size_t i = 0; i < jobs.size(); ++i) done[r->tiles[i].mediaId] = jobs[i].get();
        QMetaObject::invokeMethod(this, [this, done = std::move(done)] {
            for (auto &t : m_tiles) if (const auto k = done.find(t.mediaId); k != done.end()) m_images[t.mediaId] = k->second;
            update();
        }, Qt::QueuedConnection);
    }
    m_decoders.clear();
}

QRect AnglesPanel::tile(int n) const
{
    // The number of columns that gives the largest pictures.
    const int count = std::max<int>(1, int(m_tiles.size())), gap = 6;
    const double ratio = double(m_doc->project().width) / m_doc->project().height;
    int cols = 1; double best = 0;
    for (int c = 1; c <= count; ++c) {
        const int rows = (count + c - 1) / c;
        const double w = std::min(double(width() - gap * (c + 1)) / c, (double(height() - gap * (rows + 1)) / rows) * ratio);
        if (w > best) { best = w; cols = c; }
    }
    const int w = std::max(16, int(best)), h = std::max(9, int(best / ratio));
    return {gap + (n % cols) * (w + gap), gap + (n / cols) * (h + gap), w, h};
}

void AnglesPanel::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    p.fillRect(rect(), theme::panel);
    if (m_tiles.empty()) {
        p.setPen(theme::dim);
        p.drawText(rect().adjusted(16, 16, -16, -16), Qt::AlignCenter | Qt::TextWordWrap, tr("Select several recordings of the same moment in the library, then right-click > Create a multicam.\nThey line up by their sound."));
        return;
    }
    for (int i = 0; i < int(m_tiles.size()); ++i) {
        const Tile &t = m_tiles[size_t(i)];
        const QRect r = tile(i);
        p.fillRect(r, Qt::black);
        const auto im = m_images.find(t.mediaId);
        if (t.filming && im != m_images.end() && !im->second.isNull()) {
            const QSizeF s = QSizeF(im->second.size()).scaled(r.size(), Qt::KeepAspectRatio);
            p.drawImage(QRectF(r.center().x() + .5 - s.width() / 2, r.center().y() + .5 - s.height() / 2, s.width(), s.height()), im->second);
        }
        QFont f = font(); f.setPixelSize(11);
        if (!t.filming) { p.setFont(f); p.setPen(theme::dim); p.drawText(r, Qt::AlignCenter | Qt::TextWordWrap, tr("Not filming here")); }
        p.setPen(QPen(t.current ? theme::accent : theme::line, t.current ? 3 : 1)); p.setBrush(Qt::NoBrush);
        p.drawRect(QRectF(r).adjusted(.5, .5, -.5, -.5));
        f.setBold(true); p.setFont(f);
        const QRect badge(r.left() + 5, r.top() + 5, 18, 18);
        p.setPen(Qt::NoPen); p.setBrush(t.current ? theme::accent : QColor(0, 0, 0, 170)); p.drawRoundedRect(badge, 4, 4);
        p.setPen(t.current ? theme::bg : QColor(Qt::white)); p.drawText(badge, Qt::AlignCenter, QString::number(i + 1));
        const QRect strip(r.left() + 2, r.bottom() - 18, r.width() - 4, 17);
        p.fillRect(strip, QColor(0, 0, 0, 140));
        f.setBold(false); p.setFont(f); p.setPen(Qt::white);
        const int room = strip.width() - (t.heard ? 26 : 10);
        p.drawText(strip.adjusted(5, 0, -5, 0), Qt::AlignVCenter, p.fontMetrics().elidedText(t.name, Qt::ElideMiddle, room));
        if (t.heard) theme::icon("sound").paint(&p, QRect(strip.right() - 18, strip.top() + 1, 15, 15));
    }
}

void AnglesPanel::mousePressEvent(QMouseEvent *e)
{
    if (e->button() != Qt::LeftButton) return;
    for (int i = 0; i < int(m_tiles.size()); ++i)
        if (tile(i).contains(e->pos())) { emit chosen(i, e->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier)); return; }
}

void AnglesPanel::contextMenuEvent(QContextMenuEvent *e)
{
    int n = -1;
    for (int i = 0; i < int(m_tiles.size()); ++i) if (tile(i).contains(e->pos())) n = i;
    if (n < 0) return;
    QMenu m;
    m.addAction(tr("Cut to this angle here"), this, [this, n] { emit chosen(n, false); });
    m.addAction(tr("Use it for the whole clip"), this, [this, n] { emit chosen(n, true); });
    auto *s = m.addAction(tr("Use its sound"), this, [this, n] { emit soundChosen(n); });
    const auto *f = m_doc->project().findMedia(m_tiles[size_t(n)].mediaId);
    s->setEnabled(f && f->hasAudio && !m_tiles[size_t(n)].heard);
    if (m_tiles[size_t(n)].current) m.addAction(tr("Same colours for all its clips"), this, [this] { emit lookSpread(); });
    m.addSeparator();
    auto *by = m.addMenu(tr("Correct its position"));
    const double frame = 1 / m_doc->project().fps.value();
    const std::pair<QString, double> steps[] = {{tr("One second earlier"), -1}, {tr("One frame earlier"), -frame}, {tr("One frame later"), frame}, {tr("One second later"), 1}};
    for (auto &[name, by_] : steps) by->addAction(name, this, [this, n, d = by_] { emit nudged(n, d); });
    m.exec(e->globalPos());
}

} // namespace omc
