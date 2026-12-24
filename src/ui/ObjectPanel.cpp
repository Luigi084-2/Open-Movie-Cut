// SPDX-License-Identifier: GPL-3.0-or-later
#include "ObjectPanel.h"
#include "Theme.h"
#include "Widgets.h"
#include "core/Edit.h"
#include "media/Rig.h"
#include "render/Renderer3D.h"
#include <QApplication>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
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

const Actor *ObjectPanel::current() const { const Clip *c = clip(); return c ? &c->object->actor(m_actor) : nullptr; }

void ObjectPanel::changeActor(const QString &name, const ActorFn &fn) { change(name, [&](Object3D &o, double t) { fn(o.actor(m_actor), t); }); }

std::shared_ptr<const Mesh> ObjectPanel::mesh() const
{
    const Clip *c = clip();
    const auto *m = c ? m_doc->project().findMedia(m_actor ? c->object->extras[size_t(m_actor - 1)].mediaId : c->mediaId) : nullptr;
    return m ? loadMesh(m->path) : nullptr;
}

void ObjectPanel::setActor(int n)
{
    const Clip *c = clip();
    n = c ? std::clamp(n, 0, c->object->actors() - 1) : 0;
    if (n == m_actor) { load(); return; }
    m_actor = n;
    m_paintScope = Scope::Object; m_paintTarget = 0; m_lastPart = m_lastSurface = -1;
    m_brush = {};
    if (const Actor *a = current()) for (auto &p : a->paints) if (p.scope == Scope::Object) m_brush = p.material;
    emit actorChanged(n);
    load();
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

    // ---- scene
    QFormLayout *f = group(tr("Objects of the scene"));
    m_scene = new QListWidget; m_scene->setFixedHeight(84); m_scene->setObjectName("scene"); m_scene->setUniformItemSizes(true);
    f->addRow(m_scene);
    auto *more = new QPushButton(theme::icon("plus"), tr("Add an object…"));
    m_remove = new QToolButton; m_remove->setIcon(theme::icon("delete")); m_remove->setIconSize({18, 18}); m_remove->setToolTip(tr("Remove this object from the scene"));
    auto *sceneRow = new QHBoxLayout; sceneRow->addWidget(more, 1); sceneRow->addWidget(m_remove);
    f->addRow(sceneRow);
    connect(m_scene, &QListWidget::currentRowChanged, this, [this](int i) { if (!m_loading && i >= 0) setActor(i); });
    connect(more, &QPushButton::clicked, this, [this, more] {
        QMenu menu;
        for (auto &m : m_doc->project().media) if (m.kind == MediaKind::Model) menu.addAction(m.name())->setData(m.id);
        if (!menu.isEmpty()) menu.addSeparator();
        auto *file = menu.addAction(tr("From a file…"));
        const auto *a = menu.actions().size() == 1 ? file : menu.exec(more->mapToGlobal(QPoint(0, more->height())));
        if (a && clip()) emit addRequested(m_clip, a->data().toString());
    });
    connect(m_remove, &QToolButton::clicked, this, [this] {
        const int n = m_actor;
        m_doc->apply(tr("Remove this object from the scene"), [&](Project &p) { edit::removeActor(p, m_clip, n); });
        setActor(std::max(0, n - 1));
    });

    // ---- position
    f = group(tr("Position and rotation"));
#define POSE(field, k) [this](const Object3D &o, double t) { return o.actor(m_actor).poseAt(t).field * k; }, [this](Object3D &o, double t, double v) { Actor &a = o.actor(m_actor); Pose p = a.poseAt(t); p.field = v / k; a.setPose(t, p); }
    slider(f, tr("Left / right"), -200, 200, 0, 1, " %", POSE(x, 100));
    slider(f, tr("Down / up"), -200, 200, 0, 1, " %", POSE(y, 100));
    slider(f, tr("Far / near"), -1000, 150, 0, 1, " %", POSE(z, 100));
    slider(f, tr("Tilt (X)"), -720, 720, 0, 1, " °", POSE(rx, 1));
    slider(f, tr("Turn (Y)"), -720, 720, 0, 1, " °", POSE(ry, 1));
    slider(f, tr("Roll (Z)"), -720, 720, 0, 1, " °", POSE(rz, 1));
    slider(f, tr("Size"), 1, 400, 60, 1, " %", POSE(scale, 100));
#undef POSE

    m_zUp = new QCheckBox(tr("The file points up along Z (CAD)"));
    f->addRow(m_zUp);

    // ---- animation
    f = group(tr("Animation"));
    auto tool = [&](const char *ic, const QString &tip) { auto *b = new QToolButton; b->setIcon(theme::icon(ic)); b->setIconSize({18, 18}); b->setToolTip(tip); return b; };
    auto *prev = tool("prev", tr("Previous key")), *next = tool("next", tr("Next key"));
    m_key = new QToolButton; m_key->setIcon(theme::icon("key")); m_key->setToolButtonStyle(Qt::ToolButtonTextBesideIcon); m_key->setObjectName("key");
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
        changeActor(tr("Animation key"), [](Actor &o, double t) {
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
        for (auto &k : current()->keys) if (way > 0 ? k.frame > at && best == INT64_MIN : k.frame < at) best = k.frame;
        if (best != INT64_MIN) emit seekRequested(std::clamp(best - c->in + c->start, c->start, c->end() - 1));
    };
    connect(prev, &QToolButton::clicked, this, [jump] { jump(-1); });
    connect(next, &QToolButton::clicked, this, [jump] { jump(1); });
    connect(m_ease, &QComboBox::activated, this, [this](int i) {
        changeActor(tr("Pace"), [i](Actor &o, double t) { // of the stretch that contains the playhead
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
        changeActor(tr("Animation"), [&](Actor &o, double) { applyAnimation(o, id, a, b, fps); });
    });
    connect(clear, &QPushButton::clicked, this, [this] { changeActor(tr("Remove the animation"), [](Actor &o, double t) { o.pose = o.poseAt(t); o.keys.clear(); }); });
    connect(m_blur, &QCheckBox::toggled, this, [this](bool b) { change(tr("Natural motion blur"), [b](Object3D &o, double) { o.motionBlur = b; }); });

    // ---- movements of the file
    f = group(tr("Movements of the character"));
    m_moves = f->parentWidget();
    m_box->removeWidget(m_moves); m_box->insertWidget(2, m_moves); // right under the objects
    m_act = combo(); m_act->setObjectName("movement");
    f->addRow(tr("Plays"), m_act);
    m_actHere = new QPushButton(tr("Change movement from here")); m_actHere->setObjectName("here"); m_actHere->setToolTip(tr("The character goes gently from one movement to the next at the playhead"));
    m_actRemove = new QPushButton(tr("Remove this change"));
    f->addRow(m_actHere); f->addRow(m_actRemove);
    slider(f, tr("Speed"), 10, 400, 100, 0, " %", [this](const Object3D &o, double) { const Actor &a = o.actor(m_actor); return a.acts.empty() ? 100 : a.acts[actNow(a)].speed * 100; },
        [this](Object3D &o, double, double v) { Actor &a = o.actor(m_actor); if (a.acts.empty()) { const auto m = mesh(); if (!m || actionsOf(*m).isEmpty()) return; a.setAct(clip()->in, {0, {}, actionsOf(*m)[0]}); } a.acts[actNow(a)].speed = v / 100; });
    slider(f, tr("Blend"), 0, 2, 0.3, 2, " s", [this](const Object3D &o, double) { return o.actor(m_actor).blend; }, [this](Object3D &o, double, double v) { o.actor(m_actor).blend = v; });
    m_loop = new QCheckBox(tr("Again and again")); m_inPlace = new QCheckBox(tr("Walk on the spot"));
    m_inPlace->setToolTip(tr("The movement no longer carries the character away: move it with a path or animation keys"));
    f->addRow(m_loop); f->addRow(m_inPlace);
    auto firstAct = [this](Actor &a) -> Act * { // the implied movement becomes a real one
        if (a.acts.empty()) { const auto m = mesh(); if (!m || actionsOf(*m).isEmpty()) return nullptr; a.setAct(clip()->in, {0, {}, actionsOf(*m)[0]}); }
        return &a.acts[actNow(a)];
    };
    connect(m_act, &QComboBox::activated, this, [this](int i) {
        const auto d = m_act->itemData(i).toStringList();
        if (d.isEmpty()) { load(); addMovementsFile(); return; }
        changeActor(tr("Movement"), [&](Actor &a, double) { if (a.acts.empty()) a.setAct(clip()->in, {0, d[0], d[1]}); else { Act &x = a.acts[actNow(a)]; x.file = d[0]; x.name = d[1]; } });
    });
    connect(m_actHere, &QPushButton::clicked, this, [this, firstAct] {
        // The next one in the list, ready to be changed.
        int i = m_act->currentIndex() + 1;
        if (i >= m_act->count() || m_act->itemData(i).toStringList().isEmpty()) i = 0;
        const auto d = m_act->itemData(i).toStringList();
        if (d.isEmpty()) return;
        changeActor(tr("Movement"), [&](Actor &a, double t) { firstAct(a); a.setAct(std::llround(t), {0, d[0], d[1]}); });
    });
    connect(m_actRemove, &QPushButton::clicked, this, [this] { changeActor(tr("Movement"), [&](Actor &a, double) { if (!a.acts.empty()) a.acts.erase(a.acts.begin() + std::ptrdiff_t(actNow(a))); }); });
    connect(m_loop, &QCheckBox::toggled, this, [this, firstAct](bool b) { changeActor(tr("Movement"), [&](Actor &a, double) { if (Act *x = firstAct(a)) x->loop = b; }); });
    connect(m_inPlace, &QCheckBox::toggled, this, [this](bool b) { changeActor(tr("Movement"), [&](Actor &a, double) { a.inPlace = b; }); });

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
    slider(f, tr("Starts at"), 0, 60, 0, 2, " s", [this, seconds](const Object3D &all, double) { const Clip *c = clip(); const Actor &o = all.actor(m_actor); return seconds(double(o.path.from - (c ? c->in : 0))); },
        [this](Object3D &all, double, double v) { Actor &o = all.actor(m_actor); o.path.from = clip()->in + m_doc->project().toFrames(v); o.path.to = std::max(o.path.to, o.path.from + 1); });
    slider(f, tr("Lasts"), 0.1, 60, 5, 2, " s", [this, seconds](const Object3D &all, double) { const Actor &o = all.actor(m_actor); return seconds(double(o.path.to - o.path.from)); },
        [this](Object3D &all, double, double v) { Actor &o = all.actor(m_actor); o.path.to = o.path.from + std::max<int64_t>(1, m_doc->project().toFrames(v)); });
    slider(f, tr("Laps"), 1, 20, 1, 0, "", [this](const Object3D &o, double) { return double(o.actor(m_actor).path.loops); }, [this](Object3D &o, double, double v) { o.actor(m_actor).path.loops = int(std::lround(v)); });
    f->addRow(m_erase);
    connect(m_draw, &QPushButton::toggled, this, [this](bool on) { if (!m_loading) emit toolRequested(on ? Tool3D::Path : Tool3D::Move); });
    connect(m_erase, &QPushButton::clicked, this, [this] { changeActor(tr("Erase the path"), [](Actor &o, double) { o.path = {}; }); });
    connect(m_closed, &QCheckBox::toggled, this, [this](bool b) { changeActor(tr("Closed loop"), [b](Actor &o, double) { o.path.closed = b; }); });
    connect(m_orient, &QCheckBox::toggled, this, [this](bool b) { changeActor(tr("Look where it goes"), [b](Actor &o, double) { o.path.orient = b; }); });
    connect(m_pathEase, &QComboBox::activated, this, [this](int i) { changeActor(tr("Pace"), [i](Actor &o, double) { o.path.ease = Ease(i); }); });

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

    m_backdrop = new QCheckBox(tr("Show the surroundings and the floor"));
    m_backdrop->setToolTip(tr("Off: the scene is laid over the video. On: it is a film of its own"));
    f->addRow(m_backdrop);
    connect(m_backdrop, &QCheckBox::toggled, this, [this](bool b) { change(tr("Surroundings"), [b](Object3D &o, double) { o.backdrop = b; }); });
    m_floor = new QPushButton(tr("Colour of the floor…"));
    f->addRow(m_floor);
    connect(m_floor, &QPushButton::clicked, this, [this] {
        const Clip *c = clip();
        const QColor k = c ? QColorDialog::getColor(c->object->floor, this, tr("Colour of the floor…")) : QColor();
        if (k.isValid()) change(tr("Surroundings"), [k](Object3D &o, double) { o.floor = k; });
    });

    // ---- camera
    f = group(tr("Camera"));
    m_cameraTop = f->parentWidget();
#define CAM(field, k) [](const Object3D &o, double t) { return o.cameraAt(t).field * k; }, [](Object3D &o, double t, double v) { Camera3D c = o.cameraAt(t); c.field = v / k; o.setCamera(t, c); }
    auto *cprev = tool("prev", tr("Previous key")), *cnext = tool("next", tr("Next key"));
    m_camKey = new QToolButton; m_camKey->setIcon(theme::icon("key")); m_camKey->setToolButtonStyle(Qt::ToolButtonTextBesideIcon); m_camKey->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto *crow = new QHBoxLayout; crow->addWidget(cprev); crow->addWidget(m_camKey, 1); crow->addWidget(cnext);
    f->addRow(crow);
    m_camAnimation = combo(); m_camAnimation->setObjectName("cameraMovement");
    m_camAnimation->addItem(tr("Ready-made camera movement…"), "");
    for (auto &a : cameraPresets()) m_camAnimation->addItem(objectText(a.name), a.id);
    f->addRow(m_camAnimation);
    m_camEase = combo(); eases(m_camEase);
    f->addRow(tr("Pace"), m_camEase);
    slider(f, tr("Turn around"), -360, 360, 0, 1, " °", CAM(turn, 1));
    slider(f, tr("Seen from above"), -89, 89, 12, 1, " °", CAM(tilt, 1));
    slider(f, tr("Lean"), -90, 90, 0, 1, " °", CAM(roll, 1));
    slider(f, tr("Distance"), 5, 1000, 100, 0, " %", CAM(distance, 100));
    slider(f, tr("Field of view"), 5, 90, 30, 1, " °", CAM(fov, 1));
    slider(f, tr("Looks at: left / right"), -300, 300, 0, 1, " %", CAM(x, 100));
    slider(f, tr("Looks at: down / up"), -200, 300, 0, 1, " %", CAM(y, 100));
    slider(f, tr("Looks at: far / near"), -300, 300, 0, 1, " %", CAM(z, 100));
    slider(f, tr("Blur of the background"), 0, 100, 0, 0, " %", CAM(blur, 100));
    slider(f, tr("Sharp point: far / near"), -300, 300, 0, 1, " %", CAM(focus, 100));
    slider(f, tr("Held by hand"), 0, 100, 0, 0, " %", F(shake, 100));
#undef CAM
    auto *cclear = new QPushButton(tr("Remove the camera movement"));
    f->addRow(cclear);
    connect(m_camKey, &QToolButton::clicked, this, [this] {
        change(tr("Camera key"), [](Object3D &o, double t) {
            const int64_t at = std::llround(t);
            const Camera3D c = o.cameraAt(t);
            if (std::erase_if(o.cameraKeys, [&](auto &k) { return k.frame == at; })) { if (o.cameraKeys.empty()) o.camera = c; return; }
            if (o.cameraKeys.empty()) o.cameraKeys.push_back({at, c}); else o.setCamera(t, c);
        });
    });
    auto cjump = [this](int way) {
        const Clip *c = clip();
        if (!c) return;
        const int64_t at = std::llround(sourceFrame());
        int64_t best = INT64_MIN;
        for (auto &k : c->object->cameraKeys) if (way > 0 ? k.frame > at && best == INT64_MIN : k.frame < at) best = k.frame;
        if (best != INT64_MIN) emit seekRequested(std::clamp(best - c->in + c->start, c->start, c->end() - 1));
    };
    connect(cprev, &QToolButton::clicked, this, [cjump] { cjump(-1); });
    connect(cnext, &QToolButton::clicked, this, [cjump] { cjump(1); });
    connect(m_camEase, &QComboBox::activated, this, [this](int i) {
        change(tr("Pace"), [i](Object3D &o, double t) { for (size_t k = o.cameraKeys.size(); k-- > 0;) if (double(o.cameraKeys[k].frame) <= t || k == 0) { o.cameraKeys[k].ease = Ease(i); break; } });
    });
    connect(m_camAnimation, &QComboBox::activated, this, [this](int i) {
        const QString id = m_camAnimation->itemData(i).toString();
        m_camAnimation->setCurrentIndex(0);
        const Clip *c = clip();
        if (id.isEmpty() || !c) return;
        const int64_t a = c->in, b = c->in + c->length - 1;
        change(tr("Camera movement"), [&](Object3D &o, double) { applyCamera(o, id, a, b); });
    });
    connect(cclear, &QPushButton::clicked, this, [this] { change(tr("Remove the camera movement"), [](Object3D &o, double t) { o.camera = o.cameraAt(t); o.cameraKeys.clear(); }); });
#undef F
    connect(m_zUp, &QCheckBox::toggled, this, [this](bool b) { changeActor(tr("Orientation of the file"), [b](Actor &o, double) { o.zUp = b; }); });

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
    changeActor(name, [&](Actor &o, double) { o.paint(m_paintScope, m_paintTarget, m); });
    load();
}

void ObjectPanel::surfaceClicked(int surface, int part)
{
    m_lastSurface = surface; m_lastPart = part;
    if (m_paintScope == Scope::Object) { applyBrush(tr("Paint")); return; }
    m_paintTarget = m_paintScope == Scope::Part ? part : surface;
    const Material m = m_brush;
    const QString id = m_clip;
    m_doc->apply(tr("Paint"), [&](Project &p) { if (Clip *c = p.findClip(id); c && c->object) c->object.edit([&](Object3D &o) { o.actor(m_actor).paint(m_paintScope, m_paintTarget, m); }); });
    load();
}

void ObjectPanel::setClip(const QString &id)
{
    if (id != m_clip) {
        m_clip = id; m_actor = 0; m_paintScope = Scope::Object; m_paintTarget = 0; m_lastPart = m_lastSurface = -1;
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
        QWidget *target = t == Tool3D::Path ? static_cast<QWidget *>(m_draw) : t == Tool3D::Paint ? static_cast<QWidget *>(m_scope) : t == Tool3D::Camera ? m_cameraTop : nullptr;
        a->verticalScrollBar()->setValue(target ? std::max(0, target->mapTo(a->widget(), QPoint(0, 0)).y() - 34) : 0);
    }
}

size_t ObjectPanel::actNow(const Actor &a) const
{
    const double t = sourceFrame();
    size_t n = 0;
    while (n + 1 < a.acts.size() && double(a.acts[n + 1].frame) <= t) ++n;
    return n;
}

void ObjectPanel::addMovementsFile()
{
    QSettings s;
    const QStringList l = QFileDialog::getOpenFileNames(this, tr("Movements from other files"), s.value("importDir").toString(), tr("Animated 3D files") + " (*.fbx *.glb *.gltf)");
    if (l.isEmpty()) return;
    s.setValue("importDir", QFileInfo(l[0]).absolutePath());
    addMovements(l);
}

void ObjectPanel::addMovements(const QStringList &files)
{
    QString first, name, bad;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    for (auto &f : files) {
        QString e;
        const auto m = loadMotion(f, &e);
        if (!m || actionsOf(*m).isEmpty()) { bad = QFileInfo(f).fileName() + ": " + (m ? tr("there is no movement in this file.") : e); continue; }
        if (!m_moveFiles.contains(f)) m_moveFiles << f;
        if (first.isEmpty()) { first = f; name = actionsOf(*m)[0]; }
    }
    QApplication::restoreOverrideCursor();
    if (!bad.isEmpty()) QMessageBox::warning(this, tr("Movements from other files"), bad);
    if (first.isEmpty()) return;
    changeActor(tr("Movement"), [&](Actor &a, double) { if (a.acts.empty()) a.setAct(clip()->in, {0, first, name}); else { Act &x = a.acts[actNow(a)]; x.file = first; x.name = name; } });
    load();
}

void ObjectPanel::loadMovements()
{
    const auto m = mesh();
    const bool can = m && m->rig && (m->rig->skeleton || !m->rig->actions.empty());
    m_moves->setVisible(can);
    if (!can) return;
    const Actor &a = *current();
    QStringList files = m_moveFiles;
    for (auto &x : a.acts) if (!x.file.isEmpty() && !files.contains(x.file)) files << x.file;
    m_act->clear();
    for (auto &n : actionsOf(*m)) m_act->addItem(n, QStringList{QString(), n});
    for (auto &f : files) if (const auto x = loadMotion(f)) {
        const auto l = actionsOf(*x);
        for (auto &n : l) m_act->addItem(l.size() == 1 ? QFileInfo(f).completeBaseName() : QFileInfo(f).completeBaseName() + " · " + n, QStringList{f, n}); // the name given by the site is often the same everywhere
    }
    m_act->addItem(tr("Stands still"), QStringList{QString(), kNoMove});
    m_act->addItem(tr("From other files…"));
    int now = m->rig->actions.empty() ? m_act->count() - 2 : 0; // without movement of its own, it stands still
    const Act *act = a.acts.empty() ? nullptr : &a.acts[actNow(a)];
    if (act) { now = m_act->count() - 2; for (int i = 0; i < m_act->count(); ++i) if (m_act->itemData(i).toStringList() == QStringList{act->file, act->name}) now = i; }
    m_act->setCurrentIndex(now);
    const bool still = m_act->itemData(now).toStringList().value(1) == kNoMove;
    m_loop->setChecked(!act || act->loop); m_loop->setEnabled(!still);
    m_inPlace->setChecked(a.inPlace); m_inPlace->setEnabled(m->rig->root >= 0);
    m_actRemove->setVisible(a.acts.size() > 1);
}

void ObjectPanel::load()
{
    const Clip *c = clip();
    if (!c || m_loading) return;
    m_loading = true;
    if (m_actor >= c->object->actors()) { m_actor = 0; emit actorChanged(0); }
    const Object3D &scene = *c->object;
    const Actor &o = scene.actor(m_actor);
    const double t = sourceFrame();
    auto mediaOf = [&](int i) { return m_doc->project().findMedia(i ? scene.extras[size_t(i - 1)].mediaId : c->mediaId); };
    if (m_scene->count() != scene.actors()) { m_scene->clear(); for (int i = 0; i < scene.actors(); ++i) m_scene->addItem(QString()); }
    for (int i = 0; i < scene.actors(); ++i) { const auto *x = mediaOf(i); m_scene->item(i)->setText(x ? x->name() : tr("Missing media")); }
    m_scene->setCurrentRow(m_actor);
    m_remove->setEnabled(scene.actors() > 1);
    loadMovements();
    const auto *m = mediaOf(m_actor);
    m_info->setText(m ? m->codec : QString());
    for (auto &b : m_bound) b.w->setValue(b.get(scene, t));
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
    m_light->setCurrentIndex(scene.light);
    m_shadow->setChecked(scene.shadow); m_zUp->setChecked(o.zUp); m_blur->setChecked(scene.motionBlur);
    m_backdrop->setChecked(scene.backdrop); m_floor->setEnabled(scene.backdrop);
    px.fill(scene.floor); m_floor->setIcon(px); m_floor->setIconSize(px.size());
    const bool chere = std::any_of(scene.cameraKeys.begin(), scene.cameraKeys.end(), [&](auto &k) { return k.frame == std::llround(t); });
    m_camKey->setText(chere ? tr("Remove this key") : scene.cameraKeys.empty() ? tr("Start the movement here") : tr("Add a key here"));
    m_camEase->setEnabled(scene.cameraKeys.size() > 1);
    if (!scene.cameraKeys.empty()) {
        Ease e = scene.cameraKeys.front().ease;
        for (auto &k : scene.cameraKeys) if (double(k.frame) <= t) e = k.ease;
        m_camEase->setCurrentIndex(int(e));
    }
    m_loading = false;
}

} // namespace omc
