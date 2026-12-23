// SPDX-License-Identifier: GPL-3.0-or-later
// The live studio: scenes, sources, sound mixer, streaming and recording.
#pragma once
#include "live/LiveEngine.h"
#include <QMainWindow>
class QComboBox;
class QFormLayout;
class QLabel;
class QListWidget;
class QMenu;
class QPushButton;
class QSpinBox;
class QToolButton;
class QVBoxLayout;

namespace omc {
class StudioCanvas;
class ValueSlider;

// Sound level, -60 to 0 dB, with a peak that lingers.
class LevelBar : public QWidget {
public:
    explicit LevelBar(QWidget *parent = nullptr);
    void set(float left, float right);
protected:
    void paintEvent(QPaintEvent *) override;
private:
    double m_level[2] = {-90, -90}, m_peak[2] = {-90, -90};
    int m_hold[2] = {0, 0};
};

class StudioWindow : public QMainWindow {
    Q_OBJECT
public:
    // timeline: the montage in progress, playable as a source. devices = false for the tests.
    explicit StudioWindow(std::function<Snapshot()> timeline, bool devices = true, QWidget *parent = nullptr);
    ~StudioWindow() override;
    LiveEngine *engine() { return m_engine; }
    const LiveSetup &setup() const { return m_setup; }
    void edit(const std::function<void(LiveSetup &)> &, const QString &merge = {}); // undoable
    void addSource(LiveSource);
    void addFiles(const QStringList &);
    static QString kindName(SourceKind);
signals:
    void recorded(const QString &path);          // to be placed in the library
protected:
    void closeEvent(QCloseEvent *) override;
private:
    void refresh();                              // everything, from m_setup
    void refreshSources();
    void refreshMixer();
    void buildProperties();
    void loadProperties();
    void change(const std::function<void(LiveSource &)> &, const QString &merge);
    LiveSource *current();
    void fillAddMenu();
    void sourceMenu(const QPoint &);
    void showSettings();
    void toggleLive();
    void toggleRecord();
    void tick();
    void undo(bool redo);

    LiveSetup m_setup;
    std::function<Snapshot()> m_timeline;
    LiveEngine *m_engine;
    QString m_source, m_built;
    bool m_loading = false, m_devices;
    std::vector<LiveSetup> m_undo, m_redo;
    QString m_merge; qint64 m_mergeAt = 0;
    std::optional<LiveSource> m_copied;

    StudioCanvas *m_canvas;
    QListWidget *m_scenes, *m_sources;
    QWidget *m_mixer, *m_props;
    QVBoxLayout *m_mixerBox, *m_propsBox;
    QMenu *m_add;
    QComboBox *m_transition;
    QSpinBox *m_transitionMs;
    QPushButton *m_live, *m_record;
    QLabel *m_liveInfo, *m_recordInfo, *m_status;
    struct Strip { QString id; LevelBar *bar; };
    std::vector<Strip> m_strips;
    LevelBar *m_master;
    QString m_mixerShape;
    std::vector<std::function<void(const LiveSource &)>> m_loaders;
    QTimer m_timer, m_save;
};

} // namespace omc
