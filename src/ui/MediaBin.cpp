// SPDX-License-Identifier: GPL-3.0-or-later
#include "MediaBin.h"
#include "Theme.h"
#include "TimelineWidget.h"
#include "media/AssetCache.h"
#include "media/Proxies.h"
#include <QContextMenuEvent>
#include <QFileInfo>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <cmath>

namespace omc {

static constexpr QSize kIcon{128, 72};

MediaBin::MediaBin(Document *d, AssetCache *a, Proxies *x, QWidget *parent) : QListWidget(parent), m_doc(d), m_assets(a), m_proxies(x)
{
    setViewMode(IconMode);
    setIconSize(kIcon);
    setGridSize({148, 116});
    setResizeMode(Adjust);
    setMovement(Static);
    setWordWrap(false);
    setTextElideMode(Qt::ElideMiddle);
    setSelectionMode(ExtendedSelection);
    setDragEnabled(true);
    setAcceptDrops(true);
    setDragDropMode(DragDrop);
    setDefaultDropAction(Qt::CopyAction);
    setMinimumWidth(170);
    connect(d, &Document::changed, this, &MediaBin::rebuild);
    connect(a, &AssetCache::updated, this, &MediaBin::refreshIcons);
    connect(x, &Proxies::progressed, this, &MediaBin::refreshIcons);
    connect(x, &Proxies::ready, this, &MediaBin::refreshIcons);
}

QStringList MediaBin::selectedMedia() const
{
    QStringList l;
    for (auto *i : selectedItems()) l << i->data(Qt::UserRole).toString();
    return l;
}

void MediaBin::rebuild()
{
    QStringList ids;
    for (auto &m : m_doc->project().media) ids << (m.nest ? m.id + m.title : m.id);
    for (auto &m : m_doc->project().multicams) ids << m.id;
    if (ids == m_names) { if (std::any_of(m_doc->project().media.begin(), m_doc->project().media.end(), [](auto &m) { return bool(m.nest); })) refreshIcons(); return; }
    m_names = ids; m_ids.clear();
    for (auto &m : m_doc->project().media) m_ids << m.id;
    for (auto &m : m_doc->project().multicams) m_ids << m.id;
    clear();
    for (auto &m : m_doc->project().media) {
        auto *i = new QListWidgetItem(m.name(), this);
        i->setData(Qt::UserRole, m.id);
        QString tip = m.nest ? tr("Nested edit: right-click to open it") : m.path;
        if (m.width) tip += QString("\n%1 × %2").arg(m.width).arg(m.height);
        if (m.kind == MediaKind::Video) tip += QString(" · %1 fps").arg(m.fps.value(), 0, 'g', 5);
        if (m.kind == MediaKind::Model) tip += "\n" + m.codec;
        if (m.hasAudio) tip += "\n" + m.soundInfo();
        if (m.duration > 0) tip += "\n" + timecode(int64_t(m.duration * 25), {25, 1}).left(8);
        if (!m.nest && !QFileInfo::exists(m.path)) { tip += "\n" + tr("File not found"); i->setForeground(theme::pink); }
        i->setToolTip(tip);
    }
    for (auto &m : m_doc->project().multicams) {
        auto *i = new QListWidgetItem(m.name, this);
        i->setData(Qt::UserRole, m.id);
        i->setToolTip(tr("Multicam, %n angle(s)", nullptr, int(m.angles.size())));
    }
    refreshIcons();
}

void MediaBin::refreshIcons()
{
    for (int n = 0; n < count(); ++n) {
        const auto *m = m_doc->project().findMedia(item(n)->data(Qt::UserRole).toString());
        if (const auto *cam = m ? nullptr : m_doc->project().findMulticam(item(n)->data(Qt::UserRole).toString())) { // up to four angles
            QPixmap px(kIcon * 2);
            px.setDevicePixelRatio(2);
            px.fill(theme::raised);
            QPainter p(&px);
            p.setRenderHint(QPainter::SmoothPixmapTransform);
            int k = 0;
            for (auto &a : cam->angles) {
                const auto *f = m_doc->project().findMedia(a.mediaId);
                if (!f || f->kind == MediaKind::Audio || k > 3) continue;
                const QRectF r(2 + (k % 2) * 63, 2 + (k / 2) * 35, 61, 33);
                p.fillRect(r, Qt::black);
                if (const QImage im = m_assets->thumbnail(*f, std::min(1.0, f->duration / 3)); !im.isNull()) {
                    const QSizeF s = QSizeF(im.size()).scaled(r.size(), Qt::KeepAspectRatio);
                    p.drawImage(QRectF(r.center().x() - s.width() / 2, r.center().y() - s.height() / 2, s.width(), s.height()), im);
                }
                ++k;
            }
            p.end();
            item(n)->setIcon(QIcon(px));
        }
        if (!m) continue;
        QPixmap px(kIcon * 2);
        px.setDevicePixelRatio(2);
        px.fill(theme::raised);
        QPainter p(&px);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        const QRectF r({0, 0}, kIcon);
        if (m->kind == MediaKind::Audio || (m->nest && !m->width)) {
            p.setPen(QPen(QColor(0x5f, 0xf0, 0xd8), 1));
            const auto *pk = m_assets->peaks(*m);
            for (int x = 0; x < kIcon.width(); x += 2) {
                float v = 0.05f;
                if (pk && !pk->empty()) {
                    const size_t a = pk->size() * size_t(x) / size_t(kIcon.width()), b = std::min(pk->size(), a + std::max<size_t>(1, pk->size() * 2 / size_t(kIcon.width())));
                    for (size_t k = a; k < b; ++k) v = std::max(v, (*pk)[k]);
                }
                p.drawLine(QPointF(x, 36 - v * 30), QPointF(x, 36 + v * 30));
            }
        } else {
            const QImage im = m_assets->thumbnail(*m, std::min(1.0, m->duration / 3));
            if (!im.isNull()) {
                const QSizeF s = QSizeF(im.size()).scaled(r.size(), Qt::KeepAspectRatio);
                p.fillRect(r, Qt::black);
                p.drawImage(QRectF(QPointF((r.width() - s.width()) / 2, (r.height() - s.height()) / 2), s), im);
            }
        }
        if (m->nest) { // recognised at first sight
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(Qt::NoPen); p.setBrush(QColor(0x1f, 0x8a, 0x70)); p.drawRoundedRect(QRectF(4, 4, 20, 18), 4, 4);
            theme::icon("nest").paint(&p, QRect(6, 5, 16, 16));
        }
        if (m->duration > 0) { // duration badge
            QString t = timecode(int64_t(std::ceil(m->duration)), {1, 1}).left(8);
            if (t.startsWith("00:")) t.remove(0, 3);
            QFont f = font(); f.setPixelSize(10); f.setBold(true); p.setFont(f);
            const QRectF b(r.right() - 38, r.bottom() - 17, 35, 14);
            p.setPen(Qt::NoPen); p.setBrush(QColor(0, 0, 0, 170)); p.drawRoundedRect(b, 3, 3);
            p.setPen(Qt::white); p.drawText(b, Qt::AlignCenter, t);
        }
        if (const int pc = m_proxies->percent(m->path); pc >= 0) {
            QFont f = font(); f.setPixelSize(10); p.setFont(f);
            p.setPen(Qt::NoPen); p.setBrush(QColor(0, 0, 0, 190)); p.drawRoundedRect(QRectF(3, 3, 62, 15), 3, 3);
            p.setPen(theme::accent); p.drawText(QRectF(3, 3, 62, 15), Qt::AlignCenter, tr("Proxy %1 %").arg(pc));
        } else if (m->bits > 16 || m->sampleRate > 48000) {
            QFont f = font(); f.setPixelSize(10); f.setBold(true); p.setFont(f);
            const QString t = QString("%1/%2").arg(m->bits ? QString::number(m->bits) : "HD").arg(m->sampleRate / 1000.0);
            const double tw = p.fontMetrics().horizontalAdvance(t) + 10;
            p.setPen(Qt::NoPen); p.setBrush(QColor(0, 0, 0, 170)); p.drawRoundedRect(QRectF(3, 3, tw, 15), 3, 3);
            p.setPen(QColor(0xff, 0xd6, 0x00)); p.drawText(QRectF(3, 3, tw, 15), Qt::AlignCenter, t);
        }
        p.end();
        item(n)->setIcon(QIcon(px));
    }
}

QStringList MediaBin::mimeTypes() const { return {kMediaMime, "text/uri-list"}; }

QMimeData *MediaBin::mimeData(const QList<QListWidgetItem *> &items) const
{
    QStringList ids;
    for (auto &id : m_ids) // library order, whatever the click order was
        for (auto *i : items) if (i->data(Qt::UserRole).toString() == id) ids << id;
    auto *m = new QMimeData;
    m->setData(kMediaMime, ids.join('\n').toUtf8());
    return m;
}

static bool hasFiles(const QMimeData *m)
{
    for (auto &u : m->urls()) if (u.isLocalFile()) return true;
    return false;
}

void MediaBin::dragEnterEvent(QDragEnterEvent *e) { if (hasFiles(e->mimeData())) e->acceptProposedAction(); else e->ignore(); }
void MediaBin::dragMoveEvent(QDragMoveEvent *e) { if (hasFiles(e->mimeData())) e->acceptProposedAction(); else e->ignore(); }

void MediaBin::dropEvent(QDropEvent *e)
{
    QStringList f;
    for (auto &u : e->mimeData()->urls()) if (u.isLocalFile()) f << u.toLocalFile();
    if (f.isEmpty()) return;
    e->acceptProposedAction();
    emit filesDropped(f);
}

void MediaBin::paintEvent(QPaintEvent *e)
{
    QListWidget::paintEvent(e);
    if (count()) return;
    QPainter p(viewport());
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF r = QRectF(viewport()->rect()).adjusted(14, 14, -14, -14);
    p.setPen(QPen(theme::line, 2, Qt::DashLine));
    p.drawRoundedRect(r, 12, 12);
    p.setPen(theme::dim);
    p.drawText(r, Qt::AlignCenter | Qt::TextWordWrap, tr("Drop your files here\nor double-click to import"));
}

void MediaBin::mouseDoubleClickEvent(QMouseEvent *e)
{
    if (auto *i = itemAt(e->pos())) emit addRequested(i->data(Qt::UserRole).toString());
    else emit importRequested();
}

void MediaBin::contextMenuEvent(QContextMenuEvent *e)
{
    QMenu m;
    auto *i = itemAt(e->pos());
    const QString id = i ? i->data(Qt::UserRole).toString() : QString();
    if (const auto *n = m_doc->project().findMedia(id); n && n->nest) {
        m.addAction(theme::icon("nest"), tr("Open the nested edit"), this, [this, id] { emit openRequested(id); });
        m.addAction(tr("Rename…"), this, [this, id] { emit renameRequested(id); });
        m.addAction(tr("Duplicate"), this, [this, id] { emit duplicateRequested(id); });
        m.addSeparator();
    }
    if (i) m.addAction(tr("Add at the playhead"), this, [this, i] { emit addRequested(i->data(Qt::UserRole).toString()); });
    if (selectedItems().size() > 1) m.addAction(theme::icon("angles"), tr("Create a multicam, lined up by the sound"), this, &MediaBin::multicamRequested);
    m.addAction(theme::icon("import"), tr("Import…"), this, &MediaBin::importRequested);
    if (i) { m.addSeparator(); m.addAction(theme::icon("delete"), tr("Remove from project"), this, &MediaBin::removeRequested); }
    m.exec(e->globalPos());
}

} // namespace omc
