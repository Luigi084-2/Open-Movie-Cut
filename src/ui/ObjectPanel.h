// SPDX-License-Identifier: GPL-3.0-or-later
// Settings of a 3D object: position, animation, path, materials, light.
#pragma once
#include "ObjectHandles.h"
#include "core/Document.h"
#include <QWidget>
class QCheckBox;
class QComboBox;
class QFormLayout;
class QLabel;
class QListWidget;
class QPushButton;
class QToolButton;
class QVBoxLayout;

namespace omc {
class ValueSlider;

class ObjectPanel : public QWidget {
    Q_OBJECT
public:
    explicit ObjectPanel(Document *, QWidget *parent = nullptr);
    void setClip(const QString &id);
    void setFrame(int64_t);
    void setTool(Tool3D);                      // chosen in the preview
    void surfaceClicked(int surface, int part);
    void setActor(int);                        // object of the scene being set
    void addMovements(const QStringList &files); // for the current object
    int actor() const { return m_actor; }
signals:
    void actorChanged(int);
    void addRequested(const QString &clip, const QString &media); // media empty: asks for a file
    void toolRequested(omc::Tool3D);
    void seekRequested(qint64 frame);
private:
    using Fn = std::function<void(Object3D &, double sourceFrame)>;
    void change(const QString &name, const Fn &);
    using ActorFn = std::function<void(Actor &, double sourceFrame)>;
    void changeActor(const QString &name, const ActorFn &);
    const Actor *current() const;
    std::shared_ptr<const Mesh> mesh() const;  // of the current object, already in memory
    size_t actNow(const Actor &) const;
    void loadMovements();
    void addMovementsFile();
    QWidget *m_cameraTop = nullptr;
    void load();
    const Clip *clip() const;
    double sourceFrame() const;
    QFormLayout *group(const QString &title);
    ValueSlider *slider(QFormLayout *, const QString &name, double lo, double hi, double def, int dec, const QString &suffix,
                        std::function<double(const Object3D &, double)> get, std::function<void(Object3D &, double, double)> set);
    void usePreset(int row);
    void applyBrush(const QString &name);
    void drawBalls();

    Document *m_doc;
    QString m_clip;
    int64_t m_frame = 0;
    bool m_loading = false;
    QVBoxLayout *m_box;
    QLabel *m_info, *m_target;
    QToolButton *m_key, *m_camKey;
    QListWidget *m_scene;
    QToolButton *m_remove;
    QWidget *m_moves = nullptr;
    QComboBox *m_act, *m_camEase, *m_camAnimation;
    QPushButton *m_actHere, *m_actRemove, *m_floor;
    QCheckBox *m_loop, *m_inPlace, *m_backdrop;
    QStringList m_moveFiles;                   // opened here, maybe not used yet
    int m_actor = 0;
    QPushButton *m_draw, *m_erase, *m_paint, *m_colour;
    QComboBox *m_ease, *m_animation, *m_pathEase, *m_scope, *m_pattern, *m_light;
    QCheckBox *m_closed, *m_orient, *m_shadow, *m_zUp, *m_blur;
    QListWidget *m_materials;
    Scope m_paintScope = Scope::Object;
    int m_paintTarget = 0, m_lastSurface = -1, m_lastPart = -1;
    Material m_brush;
    struct Bound { ValueSlider *w; std::function<double(const Object3D &, double)> get; };
    std::vector<Bound> m_bound;
    struct BrushBound { ValueSlider *w; double Material::*field; double scale; };
    std::vector<BrushBound> m_brushBound;
};
} // namespace omc
