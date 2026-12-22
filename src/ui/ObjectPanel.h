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
signals:
    void toolRequested(omc::Tool3D);
    void seekRequested(qint64 frame);
private:
    using Fn = std::function<void(Object3D &, double sourceFrame)>;
    void change(const QString &name, const Fn &);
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
    QToolButton *m_key;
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
