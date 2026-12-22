// SPDX-License-Identifier: GPL-3.0-or-later
#include "ObjectPanel.h"
#include "Theme.h"
#include "Widgets.h"
#include "render/Renderer3D.h"
#include <QApplication>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QFormLayout>
#include <QLabel>
#include <QListWidget>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QThreadPool>
#include <QToolButton>
#include <cmath>

namespace omc {

QFormLayout *ObjectPanel::group(const QString &title)
{
    auto *w = new QWidget;
    auto *f = new QFormLayout(w);
    f->setContentsMargins(0, 4, 0, 8); f->setVerticalSpacing(5); f->setHorizontalSpacing(8);
    f->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    f->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    auto *l = new QLabel(title);
    l->setStyleSheet(QString("color:%1;font-weight:600;").arg(theme::accent.name()));
    f->addRow(l);
    m_box->addWidget(w);
    return f;
}

const Clip *ObjectPanel::clip() const
{
    const Clip *c = m_doc->project().findClip(m_clip);
    return c && c->object ? c : nullptr;
}

double ObjectPanel::sourceFrame() const
{
    const Clip *c = clip();
    return c ? double(c->in + std::clamp(m_frame, c->start, c->end() - 1) - c->start) : 0;
}

void ObjectPanel::change(const QString &name, const Fn &fn)
{
    if (m_loading || !clip()) return;
    const double t = sourceFrame();
    m_doc->apply(name, [&](Project &p) { if (Clip *c = p.findClip(m_clip); c && c->object) c->object.edit([&](Object3D &o) { fn(o, t); }); }, name + m_clip + QString::number(t));
}

ValueSlider *ObjectPanel::slider(QFormLayout *f, const QString &name, double lo, double hi, double def, int dec, const QString &suffix,
                                 std::function<double(const Object3D &, double)> get, std::function<void(Object3D &, double, double)> set)
{
    auto *s = new ValueSlider(lo, hi, def, dec, suffix);
    f->addRow(name, s);
    connect(s, &ValueSlider::changed, this, [this, name, set](double v) { change(name, [&](Object3D &o, double t) { set(o, t, v); }); });
    m_bound.push_back({s, std::move(get)});
    return s;
}

static QComboBox *combo()
{
    auto *c = new QComboBox;
    c->setMinimumContentsLength(8);
    c->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    return c;
}

ObjectPanel::ObjectPanel(Document *d, QWidget *parent) : QWidget(parent), m_doc(d)
{
    m_box = new QVBoxLayout(this);
    m_box->setContentsMargins(0, 0, 0, 0);
    m_info = new QLabel; m_info->setWordWrap(true); m_info->setStyleSheet(QString("color:%1;").arg(theme::dim.name()));
    m_box->addWidget(m_info);

    // ---- position
    QFormLayout *f = group(tr("Position and rotation"));
#define POSE(field, k) [](const Object3D &o, double t) { return o.poseAt(t).field * k; }, [](Object3D &o, double t, double v) { Pose p = o.poseAt(t); p.field = v / k; o.setPose(t, p); }
    slider(f, tr("Left / right"), -200, 200, 0, 1, " %", POSE(x, 100));
    slider(f, tr("Down / up"), -200, 200, 0, 1, " %", POSE(y, 100));
    slider(f, tr("Far / near"), -1000, 150, 0, 1, " %", POSE(z, 100));
    slider(f, tr("Tilt (X)"), -720, 720, 0, 1, " °", POSE(rx, 1));
    slider(f, tr("Turn (Y)"), -720, 720, 0, 1, " °", POSE(ry, 1));
    slider(f, tr("Roll (Z)"), -720, 720, 0, 1, " °", POSE(rz, 1));
    slider(f, tr("Size"), 1, 400, 60, 1, " %", POSE(scale, 100));
#undef POSE

    // ---- animation
    f = group(tr("Animation"));
    auto tool = [&](const char *ic, const QString &tip) { auto *b = new QToolButton; b->setIcon(theme::icon(ic)); b->setIconSize({18, 18}); b->setToolTip(tip); return b; };
    auto *prev = tool("prev", tr("Previous key")), *next = tool("next", tr("Next key"));
    m_key = new QToolButton; m_key->setIcon(theme::icon("key")); m_key->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    auto *row = new QHBoxLayout; row->addWidget(prev); row->addWidget(m_key, 1); row->addWidget(next);
    m_key->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    f->addRow(row);
    auto *help = new QLabel(tr("Put a key, go further in the timeline, then move the object: it travels from one to the other."));
    help->setWordWrap(true); help->setStyleSheet(QString("color:%1;").arg(theme::dim.name()));
    f->addRow(help);
    auto eases = [this](QComboBox *c) { c->addItem(tr("Steady")); c->addItem(tr("Smooth")); c->addItem(tr("Jump at the end")); c->addItem(tr("Bounce")); };
    m_ease = combo(); eases(m_ease);
    f->addRow(tr("Pace"), m_ease);
    m_animation = combo();
    m_animation->addItem(tr("Ready-made animation…"), "");
    for (auto &a : animationPresets()) m_animation->addItem(objectText(a.name), a.id);
    f->addRow(m_animation);
    auto *clear = new QPushButton(tr("Remove the animation"));
    f->addRow(clear);
    m_blur = new QCheckBox(tr("Natural motion blur"));
    f->addRow(m_blur);
    connect(m_key, &QToolButton::clicked, this, [this] {
        change(tr("Animation key"), [](Object3D &o, double t) {
            const int64_t at = std::llround(t);
            const Pose p = o.poseAt(t);
            if (std::erase_if(o.keys, [&](auto &k) { return k.frame == at; })) { if (o.keys.empty()) o.pose = p; return; }
            if (o.keys.empty()) o.keys.push_back({at, p}); else o.setPose(t, p);
        });
    });
    auto jump = [this](int way) {
        const Clip *c = clip();
        if (!c) return;
        const int64_t at = std::llround(sourceFrame());
        int64_t best = INT64_MIN;
        for (auto &k : c->object->keys) if (way > 0 ? k.frame > at && best == INT64_MIN : k.frame < at) best = k.frame;
        if (best != INT64_MIN) emit seekRequested(std::clamp(best - c->in + c->start, c->start, c->end() - 1));
    };
    connect(prev, &QToolButton::clicked, this, [jump] { jump(-1); });
    connect(next, &QToolButton::clicked, this, [jump] { jump(1); });
    connect(m_ease, &QComboBox::activated, this, [this](int i) {
        change(tr("Pace"), [i](Object3D &o, double t) { // of the stretch that contains the playhead
            for (size_t k = o.keys.size(); k-- > 0;) if (double(o.keys[k].frame) <= t || k == 0) { o.keys[k].ease = Ease(i); break; }
        });
    });
    connect(m_animation, &QComboBox::activated, this, [this](int i) {
        const QString id = m_animation->itemData(i).toString();
        m_animation->setCurrentIndex(0);
        const Clip *c = clip();
        if (id.isEmpty() || !c) return;
        const int64_t a = c->in, b = c->in + c->length - 1;
        const double fps = m_doc->project().fps.value();
        change(tr("Animation"), [&](Object3D &o, double) { applyAnimation(o, id, a, b, fps); });
    });
    connect(clear, &QPushButton::clicked, this, [this] { change(tr("Remove the animation"), [](Object3D &o, double t) { o.pose = o.poseAt(t); o.keys.clear(); }); });
    connect(m_blur, &QCheckBox::toggled, this, [this](bool b) { change(tr("Natural motion blur"), [b](Object3D &o, double) { o.motionBlur = b; }); });

    // ---- path
    f = group(tr("Path"));
    m_draw = new QPushButton(tr("Draw the path in the picture")); m_draw->setCheckable(true);
    m_erase = new QPushButton(tr("Erase the path"));
    f->addRow(m_draw); 
    m_closed = new QCheckBox(tr("Closed loop")); m_orient = new QCheckBox(tr("Look where it goes"));
    f->addRow(m_closed); f->addRow(m_orient);
    m_pathEase = combo(); m_pathEase->addItem(tr("Steady")); m_pathEase->addItem(tr("Smooth"));
    f->addRow(tr("Pace"), m_pathEase);
    auto seconds = [this](double frames) { return frames / m_doc->project().fps.value(); };
    slider(f, tr("Starts at"), 0, 60, 0, 2, " s", [this, seconds](const Object3D &o, double) { const Clip *c = clip(); return seconds(double(o.path.from - (c ? c->in : 0))); },
        [this](Object3D &o, double, double v) { o.path.from = clip()->in + m_doc->project().toFrames(v); o.path.to = std::max(o.path.to, o.path.from + 1); });
    slider(f, tr("Lasts"), 0.1, 60, 5, 2, " s", [seconds](const Object3D &o, double) { return seconds(double(o.path.to - o.path.from)); },
        [this](Object3D &o, double, double v) { o.path.to = o.path.from + std::max<int64_t>(1, m_doc->project().toFrames(v)); });
    slider(f, tr("Laps"), 1, 20, 1, 0, "", [](const Object3D &o, double) { return double(o.path.loops); }, [](Object3D &o, double, double v) { o.path.loops = int(std::lround(v)); });
    f->addRow(m_erase);
    connect(m_draw, &QPushButton::toggled, this, [this](bool on) { if (!m_loading) emit toolRequested(on ? Tool3D::Path : Tool3D::Move); });
    connect(m_erase, &QPushButton::clicked, this, [this] { change(tr("Erase the path"), [](Object3D &o, double) { o.path = {}; }); });
    connect(m_closed, &QCheckBox::toggled, this, [this](bool b) { change(tr("Closed loop"), [b](Object3D &o, double) { o.path.closed = b; }); });
    connect(m_orient, &QCheckBox::toggled, this, [this](bool b) { change(tr("Look where it goes"), [b](Object3D &o, double) { o.path.orient = b; }); });
    connect(m_pathEase, &QComboBox::activated, this, [this](int i) { change(tr("Pace"), [i](Object3D &o, double) { o.path.ease = Ease(i); }); });

    // ---- materials
    f = group(tr("Paint and materials"));
    m_scope = combo();
    m_scope->addItem(tr("The whole object")); m_scope->addItem(tr("One part")); m_scope->addItem(tr("One surface"));
    m_paint = new QPushButton(tr("Paint by clicking in the picture")); m_paint->setCheckable(true);
    m_target = new QLabel; m_target->setWordWrap(true); m_target->setStyleSheet(QString("color:%1;").arg(theme::dim.name()));
    f->addRow(tr("Paints"), m_scope); f->addRow(m_paint); f->addRow(m_target);
    m_materials = new QListWidget;
    m_materials->setViewMode(QListView::IconMode); m_materials->setMovement(QListView::Static); m_materials->setResizeMode(QListView::Adjust);
    m_materials->setIconSize({52, 52}); m_materials->setGridSize({64, 64}); m_materials->setFixedHeight(268); m_materials->setSpacing(0);
    for (auto &m : materialPresets()) {
        auto *i = new QListWidgetItem(m_materials);
        i->setToolTip(objectText(m.group) + " · " + objectText(m.name));
        i->setSizeHint({62, 62});
    }
    f->addRow(m_materials);
    m_colour = new QPushButton(tr("Colour…"));
    f->addRow(m_colour);
    auto own = [&](const QString &name, double lo, double hi, double def, int dec, const QString &suffix, double Material::*field, double k) {
        auto *s = new ValueSlider(lo, hi, def, dec, suffix);
        f->addRow(name, s);
        connect(s, &ValueSlider::changed, this, [this, field, k, name](double v) { m_brush.*field = v / k; applyBrush(name); });
        m_brushBound.push_back({s, field, k});
    };
    own(tr("Roughness"), 2, 100, 35, 0, " %", &Material::rough, 100);
    own(tr("Metal"), 0, 100, 0, 0, " %", &Material::metal, 100);
    own(tr("Varnish"), 0, 100, 0, 0, " %", &Material::coat, 100);
    own(tr("Transparency"), 0, 98, 0, 0, " %", &Material::glass, 100);
    own(tr("Light given off"), 0, 500, 0, 0, " %", &Material::glow, 100);
    m_pattern = combo();
    for (auto *n : kPatterns) m_pattern->addItem(objectText(n));
    f->addRow(tr("Texture"), m_pattern);
    own(tr("Texture size"), 10, 500, 100, 0, " %", &Material::patternSize, 100);
    connect(m_scope, &QComboBox::activated, this, [this](int i) {
        m_paintScope = Scope(i);
        m_paintTarget = i == 1 ? m_lastPart : i == 2 ? m_lastSurface : 0;
        if (i && !m_paint->isChecked()) m_paint->setChecked(true);
        load();
    });
    connect(m_paint, &QPushButton::toggled, this, [this](bool on) { if (!m_loading) emit toolRequested(on ? Tool3D::Paint : Tool3D::Move); });
    connect(m_materials, &QListWidget::itemClicked, this, [this] { usePreset(m_materials->currentRow()); });
    connect(m_pattern, &QComboBox::activated, this, [this](int i) { m_brush.pattern = i; applyBrush(tr("Texture")); });
    connect(m_colour, &QPushButton::clicked, this, [this] {
        const QColor c = QColorDialog::getColor(m_brush.colour, this, tr("Colour of the object"));
        if (c.isValid()) { m_brush.colour = c; applyBrush(tr("Colour")); }
    });

    // ---- light
    f = group(tr("Light and floor"));
    m_light = combo();
    for (auto *n : kLights) m_light->addItem(objectText(n));
    f->addRow(tr("Surroundings"), m_light);
    connect(m_light, &QComboBox::activated, this, [this](int i) { change(tr("Surroundings"), [i](Object3D &o, double) { o.light = i; }); });
#define F(field, k) [](const Object3D &o, double) { return o.field * k; }, [](Object3D &o, double, double v) { o.field = v / k; }
    slider(f, tr("Brightness"), 0, 400, 100, 0, " %", F(lightPower, 100));
    slider(f, tr("Direction"), -180, 180, -40, 0, " °", F(lightAngle, 1));
    slider(f, tr("Height of the light"), 0, 90, 50, 0, " °", F(lightHeight, 1));
    slider(f, tr("Softness"), 0, 100, 40, 0, " %", F(softness, 100));
    m_shadow = new QCheckBox(tr("Shadow on the floor"));
    f->addRow(m_shadow);
    connect(m_shadow, &QCheckBox::toggled, this, [this](bool b) { change(tr("Shadow on the floor"), [b](Object3D &o, double) { o.shadow = b; }); });
    slider(f, tr("Darkness"), 0, 100, 60, 0, " %", F(shadowPower, 100));
    slider(f, tr("Shiny floor"), 0, 100, 0, 0, " %", F(reflection, 100));
    slider(f, tr("Floor height"), -200, 100, -30, 1, " %", F(ground, 100));

    f = group(tr("Camera"));
    slider(f, tr("Seen from above"), -10, 89, 12, 1, " °", F(tilt, 1));
    slider(f, tr("Field of view"), 5, 90, 30, 1, " °", F(fov, 1));
#undef F
    m_zUp = new QCheckBox(tr("The file points up along Z (CAD)"));
    f->addRow(m_zUp);
    connect(m_zUp, &QCheckBox::toggled, this, [this](bool b) { change(tr("Orientation of the file"), [b](Object3D &o, double) { o.zUp = b; }); });

    connect(d, &Document::changed, this, &ObjectPanel::load);
}

// The balls take a moment: drawn in the background the first time the panel is used.
void ObjectPanel::drawBalls()
{
    static bool asked = false;
    static QList<QImage> balls;
    if (!balls.isEmpty()) { for (int i = 0; i < balls.size(); ++i) m_materials->item(i)->setIcon(QPixmap::fromImage(balls[i])); return; }
    if (asked) return;
    asked = true;
    QPointer<ObjectPanel> self(this);
    QThreadPool::globalInstance()->start([self] {
        QList<QImage> l;
        for (auto &m : materialPresets()) l << materialBall(m.material, 104);
        QMetaObject::invokeMethod(qApp, [self, l] {
            balls = l;
            if (self) self->drawBalls(); else asked = false;
        }, Qt::QueuedConnection);
    });
}

void ObjectPanel::usePreset(int row)
{
    if (row < 0) return;
    m_brush = materialPresets()[size_t(row)].material;
    applyBrush(tr("Paint"));
}

void ObjectPanel::applyBrush(const QString &name)
{
    if (m_loading) return;
    if (m_paintScope != Scope::Object && m_paintTarget < 0) { load(); return; } // kept for the next click
    const Material m = m_brush;
    change(name, [&](Object3D &o, double) { o.paint(m_paintScope, m_paintTarget, m); });
    load();
}

void ObjectPanel::surfaceClicked(int surface, int part)
{
    m_lastSurface = surface; m_lastPart = part;
    if (m_paintScope == Scope::Object) { applyBrush(tr("Paint")); return; }
    m_paintTarget = m_paintScope == Scope::Part ? part : surface;
    const Material m = m_brush;
    const QString id = m_clip;
    m_doc->apply(tr("Paint"), [&](Project &p) { if (Clip *c = p.findClip(id); c && c->object) c->object.edit([&](Object3D &o) { o.paint(m_paintScope, m_paintTarget, m); }); });
    load();
}

void ObjectPanel::setClip(const QString &id)
{
    if (id != m_clip) {
        m_clip = id; m_paintScope = Scope::Object; m_paintTarget = 0; m_lastPart = m_lastSurface = -1;
        m_brush = {};
        if (const Clip *c = clip()) for (auto &p : c->object->paints) if (p.scope == Scope::Object) m_brush = p.material;
    }
    if (clip()) drawBalls();
    load();
}

void ObjectPanel::setFrame(int64_t f) { if (f != m_frame) { m_frame = f; if (isVisible()) load(); } }

void ObjectPanel::setTool(Tool3D t)
{
    const bool was = m_loading;
    m_loading = true;
    m_draw->setChecked(t == Tool3D::Path); m_paint->setChecked(t == Tool3D::Paint);
    m_loading = was;
    // Brings the settings of the tool into view.
    QWidget *w = parentWidget();
    while (w && !qobject_cast<QScrollArea *>(w)) w = w->parentWidget();
    if (auto *a = static_cast<QScrollArea *>(w)) {
        QWidget *target = t == Tool3D::Path ? static_cast<QWidget *>(m_draw) : t == Tool3D::Paint ? static_cast<QWidget *>(m_scope) : nullptr;
        a->verticalScrollBar()->setValue(target ? std::max(0, target->mapTo(a->widget(), QPoint(0, 0)).y() - 34) : 0);
    }
}

void ObjectPanel::load()
{
    const Clip *c = clip();
    if (!c || m_loading) return;
    m_loading = true;
    const Object3D &o = *c->object;
    const double t = sourceFrame();
    const auto *m = m_doc->project().findMedia(c->mediaId);
    m_info->setText(m ? m->codec : QString());
    for (auto &b : m_bound) b.w->setValue(b.get(o, t));
    const bool here = std::any_of(o.keys.begin(), o.keys.end(), [&](auto &k) { return k.frame == std::llround(t); });
    m_key->setText(here ? tr("Remove this key") : o.keys.empty() ? tr("Start the animation here") : tr("Add a key here"));
    m_ease->setEnabled(o.keys.size() > 1);
    if (!o.keys.empty()) {
        Ease e = o.keys.front().ease;
        for (auto &k : o.keys) if (double(k.frame) <= t) e = k.ease;
        m_ease->setCurrentIndex(int(e));
    }
    m_closed->setChecked(o.path.closed); m_orient->setChecked(o.path.orient); m_pathEase->setCurrentIndex(std::min(1, int(o.path.ease)));
    m_erase->setEnabled(!o.path.points.empty());
    m_scope->setCurrentIndex(int(m_paintScope));
    m_target->setText(m_paintScope == Scope::Object ? tr("Choose a material: it covers the whole object.")
        : m_paintTarget < 0 ? tr("Choose a material, then click on the object.") : m_paintScope == Scope::Part ? tr("Part %1 · click another one to paint it too.").arg(m_paintTarget + 1)
        : tr("Surface %1 · click another one to paint it too.").arg(m_paintTarget + 1));
    for (auto &b : m_brushBound) b.w->setValue(m_brush.*(b.field) * b.scale);
    m_pattern->setCurrentIndex(m_brush.pattern);
    QPixmap px(40, 16); px.fill(m_brush.colour);
    m_colour->setIcon(px); m_colour->setIconSize(px.size());
    m_light->setCurrentIndex(o.light);
    m_shadow->setChecked(o.shadow); m_zUp->setChecked(o.zUp); m_blur->setChecked(o.motionBlur);
    m_loading = false;
}

} // namespace omc
