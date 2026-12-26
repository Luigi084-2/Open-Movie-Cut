// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Document.h"
#include "engine/Playback.h"
#include "media/AssetCache.h"
#include "media/Proxies.h"
#include "ui/TimelineWidget.h"
#include "update/Updater.h"
#include <QDockWidget>
#include <QMainWindow>
#include <QPointer>
#include <QThread>
#include <atomic>
#include <optional>
class QLabel;

namespace omc {
class CurvesPanel;
class AnglesPanel;
class EffectsPanel;
class Inspector;
class MediaBin;
class PreviewPanel;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow();
    ~MainWindow() override;
    struct Placement { int64_t frame; int nth; };
    void importFiles(const QStringList &paths, std::optional<Placement> at = {}, const std::function<void(const QString &mediaId)> &then = {});
    bool openProject(const QString &path);
    void offerRecovery();
    void resumeAfterUpdate(bool openProjectToo);
    Document *document() { return &m_doc; }
protected:
    void closeEvent(QCloseEvent *) override;
    void dragEnterEvent(QDragEnterEvent *) override;
    void dropEvent(QDropEvent *) override;
private:
    void buildActions();
    void updateTitle();
    void rebuildRecent();
    void updateActions();
    void nestSelection();
    void openNest(const QString &media, const QString &fromClip = {});
    void leaveNests(int keep);          // back, down to this many opened edits
    void showPath();                    // where we are: the film, or an edit inside it
    bool save();
    bool saveAs();
    bool confirmClose();
    void addTitle();
    void addDrawnShape(const QPolygonF &fractions, bool closed);
    void copy(bool cut);
    void paste();
    void jumpToCut(int direction);
    void showExport();
    void createMulticam();
    void showAngle(int n, bool wholeClip);
    void editMulticam(const QString &name, int angle, const std::function<void(Project &, const Clip &, const QString &media)> &);
    void importSequence();
    void importSubtitles(QString file = {});
    void exportSubtitles();
    void showProjectSettings();
    void removeMedia();
    void setLanguage(const QString &);
    void addLayer(const QString &effect, qint64 at, int nthTrack); // "fx:id" (or "fx:" alone), "particles:id"; -1: above the rest
    void jumpToKey(bool forward);
    void applyEffect(const QString &effect, QString clip = {}, bool rightEdge = false);
    void autoColour(const QString &clip);
    void matchLoudness(const QStringList &clips, double lufs);
    void startTracking(const QRectF &output, const std::vector<QPointF> &points);
    void addToScene(const QString &clip, const QString &media); // media empty: asks for a file
    void objectOnTracker(const QString &clip, const QString &tracker, const QString &media);
    void deleteSelection(bool ripple);
    void onUpdate(const QString &version, const QString &notes, const QUrl &);
    static QString autosavePath();

    Document m_doc;
    AssetCache m_assets;
    Proxies m_proxies;
    Playback m_play;
    void openStudio();
    QPointer<class StudioWindow> m_studio;
    Updater m_updater;
    bool m_quietCheck = true;
    TimelineWidget *m_timeline;
    MediaBin *m_bin;
    EffectsPanel *m_effects;
    AnglesPanel *m_angles;
    QDockWidget *m_anglesDock, *m_curvesDock;
    CurvesPanel *m_curves;
    QList<QAction *> m_angleKeys;
    Inspector *m_inspector;
    PreviewPanel *m_preview;
    QWidget *m_crumbs; QLabel *m_path; QStringList m_inside; std::vector<int64_t> m_from; // positions to come back to
    QAction *m_openNest = nullptr, *m_unnest = nullptr, *m_freeze = nullptr, *m_backwards = nullptr;
    QMenu *m_recent = nullptr, *m_clipMenu = nullptr;
    QLabel *m_info, *m_backend, *m_output;
    QList<QAction *> m_needSelection;
    std::vector<std::pair<Clip, std::pair<bool, int>>> m_clipboard; // clip, (video, nth track)
    QTimer m_autosave;
    QString m_trackClip, m_reshape;  // m_reshape: only a new shape for this tracker
    MaskShape m_trackShape = MaskShape::Rectangle;
    QPointer<QThread> m_trackThread;
    std::shared_ptr<std::atomic<bool>> m_trackStop;
};
} // namespace omc
