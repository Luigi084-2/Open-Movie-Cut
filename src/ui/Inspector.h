// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Document.h"
#include <QTabWidget>
#include <QTimer>
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QFontComboBox;
class QFormLayout;
class QLabel;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QVBoxLayout;

namespace omc {
class RampEditor;
class ColourWheel;
class KeyButton;
class ObjectPanel;
class Scopes;
class ValueSlider;

class Inspector : public QTabWidget {
    Q_OBJECT
public:
    enum Page { Picture, Colour, SoundPage, Tracking, Object };
    explicit Inspector(Document *, QWidget *parent = nullptr);
    void setSelection(const QStringList &ids);
    void setFrame(qint64);               // animated settings show their value there
    void focusText();
    void setPicture(const QImage &);     // feeds the scopes
    ObjectPanel *objectPanel() { return m_object; }
    void playBackwards();
    void setRamp(const QString &preset); // speeds inside the clip
    void setSpeed(double);               // of the selected clips; 1 = as filmed
    MaskShape trackShape() const;        // chosen for the next object to follow
    QString videoClip() const { return m_video; }
signals:
    void seekRequested(qint64 frame);
    void drawMaskRequested();
    void autoColourRequested(const QString &clip);
    void loudnessRequested(const QStringList &clips, double lufs);
    void trackRequested(const QString &clip, omc::MaskShape shape);
    void trackerShapeRequested(const QString &clip, const QString &tracker); // to be drawn by hand
    void objectOnTrackerRequested(const QString &clip, const QString &tracker, const QString &media); // no media: ask for a file
    void titleOnTrackerRequested(const QString &clip, const QString &tracker);
private:
    using ClipFn = std::function<void(Clip &, const Project &)>;
    void load();
    QVBoxLayout *page(const QString &title);
    QWidget *group(QVBoxLayout *, const QString &title, QFormLayout *&form);
    void change(const QString &name, bool audio, bool all, const ClipFn &); // merges with the previous identical change
    QDoubleSpinBox *spin(bool audio, double lo, double hi, double step, int dec, const QString &suffix, const QString &name,
                         std::function<double(const Clip &, const Project &)> get, std::function<void(Clip &, const Project &, double)> set);
    ValueSlider *slider(QFormLayout *, bool audio, const QString &name, double lo, double hi, double def, int dec, const QString &suffix,
                        std::function<double(const Clip &)> get, std::function<void(Clip &, double)> set, const char *param = nullptr);
    QWidget *keyed(QWidget *, const QString &params, bool audio = false); // with its diamond
    void bind(KeyButton *);
    // Plain settings of the picture clips, refreshed by load().
    QCheckBox *check(QFormLayout *, const QString &name, std::function<bool(const Clip &)> get, std::function<void(Clip &, bool)> set);
    QPushButton *colour(QFormLayout *, const QString &name, std::function<QColor(const Clip &)> get, std::function<void(Clip &, QColor)> set);
    QComboBox *choice(QFormLayout *, const QString &name, const QStringList &items, std::function<int(const Clip &)> get, std::function<void(Clip &, int)> set);
    void buildText(); void buildShape();
    void buildPicture(); void buildColour(); void buildSound(); void buildTracking();
    const Tracker *currentTracker() const;
    void changeTracker(const QString &name, const std::function<void(Clip &, Tracker &)> &);

    Document *m_doc;
    QStringList m_ids, m_videos, m_audios;
    QString m_video, m_audio;            // first clip of each kind, the one displayed
    bool m_loading = false;
    QLabel *m_name, *m_empty;
    ObjectPanel *m_object;
    QCheckBox *m_key; QPushButton *m_keyColour;
    QFormLayout *m_pictureForm;
    QWidget *m_speedGroup; QDoubleSpinBox *m_speed; QComboBox *m_fill; QCheckBox *m_pitch; QLabel *m_speedNote; QComboBox *m_ramps; RampEditor *m_ramp; QCheckBox *m_mirror; QFormLayout *m_speedForm;
    QWidget *m_titleGroup, *m_pictureGroup, *m_fadeGroup, *m_transitionGroup, *m_followGroup;
    QVBoxLayout *m_picturePage, *m_objectPage;
    QWidget *m_colourContent, *m_soundContent, *m_trackContent, *m_trackerGroup;
    QPlainTextEdit *m_text;
    QFontComboBox *m_font;
    QPushButton *m_color, *m_lut, *m_lutClear;
    QCheckBox *m_bold, *m_shadow, *m_followScale, *m_followRotation, *m_lock;
    QComboBox *m_transition, *m_follow, *m_hide, *m_source, *m_maskShape, *m_maskMode, *m_maskFollow, *m_trackShape, *m_newShape;
    QCheckBox *m_maskInvert, *m_maskCurved;
    QDoubleSpinBox *m_transitionLength;
    QListWidget *m_trackers;
    ValueSlider *m_amount, *m_grow;
    ColourWheel *m_wheels[3];
    Scopes *m_scopes;
    struct Bound { QDoubleSpinBox *w; bool audio; std::function<double(const Clip &, const Project &)> get; };
    struct BoundSlider { ValueSlider *w; bool audio; std::function<double(const Clip &)> get; };
    std::vector<KeyButton *> m_keys;
    int64_t m_frame = 0; bool m_animated = false; QTimer m_refresh;
    QWidget *m_particleGroup, *m_fxGroup; QComboBox *m_particleKind; QPushButton *m_particleColour[3]; QCheckBox *m_particleWarm;
    std::vector<std::function<void(const Clip &)>> m_loaders;
    QWidget *m_motionGroup, *m_shapeGroup, *m_lookGroup; QFormLayout *m_shapeForm, *m_lookForm; QComboBox *m_textPreset, *m_blend, *m_matte;
    struct Row { QFormLayout *form; int row; std::function<bool(const Clip &)> shown; };
    std::vector<Row> m_rows;             // settings that only make sense with others
    void only(QFormLayout *f, std::function<bool(const Clip &)> shown); // the last row added
    std::vector<Bound> m_bound;
    std::vector<BoundSlider> m_sliders;
};
} // namespace omc
