// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Document.h"
#include "core/Edit.h"
#include <QAbstractScrollArea>
#include <QPixmap>

namespace omc {
class AssetCache;

constexpr const char *kMediaMime = "application/x-omc-media"; // newline separated media ids

class TimelineWidget : public QAbstractScrollArea {
    Q_OBJECT
public:
    enum class Tool { Select, Razor };
    TimelineWidget(Document *, AssetCache *, QWidget *parent = nullptr);
    struct SelectedTransition { QString clip; edit::Edge edge = edit::Edge::Left; };
    SelectedTransition selectedTransition() const { return m_transition; }
    void selectTransition(const QString &clip, edit::Edge e) { m_transition = {clip, e}; viewport()->update(); }
    QStringList selection() const { return m_selection; }
    void select(const QStringList &ids);
    int64_t playhead() const { return m_playhead; }
    bool snapping() const { return m_snap; }
    double zoom() const { return m_ppf; }
public slots:
    void setPlayhead(qint64 frame);
    void setTool(Tool t);
    void setSnapping(bool on) { m_snap = on; }
    void zoomBy(double factor) { zoomAt(factor, xOf(m_playhead)); }
    void zoomToFit();
signals:
    void seekRequested(qint64 frame);
    void selectionChanged();
    void filesDropped(const QStringList &paths, qint64 frame, int nthTrack);
    void layerDropped(const QString &effect, qint64 frame, int nthTrack); // not on a clip
    void effectDropped(const QString &effect, const QString &clip, bool rightEdge);
    void clipOpened(const QString &clip); // double click
    void contextMenuRequested(const QPoint &global);
protected:
    void paintEvent(QPaintEvent *) override;
    void resizeEvent(QResizeEvent *) override { updateBars(); }
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void mouseDoubleClickEvent(QMouseEvent *) override;
    void keyPressEvent(QKeyEvent *) override;
    void wheelEvent(QWheelEvent *) override;
    void contextMenuEvent(QContextMenuEvent *) override;
    void leaveEvent(QEvent *) override;
    void dragEnterEvent(QDragEnterEvent *) override;
    void dragMoveEvent(QDragMoveEvent *) override;
    void dragLeaveEvent(QDragLeaveEvent *) override;
    void dropEvent(QDropEvent *) override;
private:
    enum class Mode { None, Scrub, Move, TrimL, TrimR, FadeL, FadeR, TransL, TransR, TransBody, Rubber, Pan };
    struct Hit { const Clip *clip = nullptr; int track = -1; Mode zone = Mode::None; };
    static constexpr int kHeader = 138, kRuler = 30, kGap = 3;
    int trackHeight(const Track &t) const { return int((t.video ? 62 : 52) * m_vscale); }
    int trackTop(int track) const;   // viewport coordinates
    int trackAt(int y) const;        // -1 outside
    int nthTrackAt(int y, bool video) const; // may point one track beyond the last
    double xOf(double frame) const;
    int64_t frameAt(double x) const;
    int64_t tolerance() const { return std::max<int64_t>(1, int64_t(9 / m_ppf)); }
    Hit hitTest(const QPoint &) const;
    void updateBars();
    void zoomAt(double factor, double x);
    void drawClip(QPainter &, const Clip &, const Track &, const QRectF &, const QRect &visible);
    void drawRuler(QPainter &);
    void drawHeader(QPainter &, int track, const QRect &);
    bool hitTransition(const QPoint &, QString &clip, edit::Edge &, Mode &) const;
    QRectF transitionRect(int track, size_t clip, edit::Edge) const;
    void updateCursor(const QPoint &);
    void endDrag(bool keep);
    QRect headerButton(int track, int n) const;

    Document *m_doc;
    AssetCache *m_assets;
    double m_ppf = 4;                // pixels per frame
    double m_vscale = 1;
    int64_t m_playhead = 0;
    QStringList m_selection;
    Tool m_tool = Tool::Select;
    bool m_snap = true;
    Mode m_mode = Mode::None;
    Project m_base;                  // state when the drag started
    QString m_dragId;
    QPoint m_press, m_last;
    int64_t m_pressFrame = 0, m_snapLine = -1;
    bool m_moved = false, m_dragVideo = true, m_collapseOnRelease = false;
    int m_dragNth = 0;
    QRect m_rubber;
    int m_razorX = -1;
    SelectedTransition m_transition;
    QString m_dropEffect, m_dropClip; bool m_dropRight = false, m_dropFree = false;
    bool m_dropActive = false;       // external or library drag above us
    Project m_dropBase;
    QStringList m_dropMedia;
    int64_t m_dropFrame = 0; int m_dropNth = 0; bool m_dropFiles = false;
};

} // namespace omc
