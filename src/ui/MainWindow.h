// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Document.h"
#include "engine/Playback.h"
#include "media/AssetCache.h"
#include "media/Proxies.h"
#include "ui/TimelineWidget.h"
#include "update/Updater.h"
#include <QMainWindow>
#include <optional>
class QLabel;

namespace omc {
class Inspector;
class MediaBin;
class PreviewPanel;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow();
    ~MainWindow() override;
    struct Placement { int64_t frame; int nth; };
    void importFiles(const QStringList &paths, std::optional<Placement> at = {});
    bool openProject(const QString &path);
    void offerRecovery();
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
    bool save();
    bool saveAs();
    bool confirmClose();
    void addTitle();
    void copy(bool cut);
    void paste();
    void jumpToCut(int direction);
    void showExport();
    void showProjectSettings();
    void removeMedia();
    void setLanguage(const QString &);
    void onUpdate(const QString &version, const QString &notes, const QUrl &);
    static QString autosavePath();

    Document m_doc;
    AssetCache m_assets;
    Proxies m_proxies;
    Playback m_play;
    Updater m_updater;
    TimelineWidget *m_timeline;
    MediaBin *m_bin;
    Inspector *m_inspector;
    PreviewPanel *m_preview;
    QMenu *m_recent = nullptr, *m_clipMenu = nullptr;
    QLabel *m_info, *m_backend, *m_output;
    QList<QAction *> m_needSelection;
    std::vector<std::pair<Clip, std::pair<bool, int>>> m_clipboard; // clip, (video, nth track)
    QTimer m_autosave;
};
} // namespace omc
