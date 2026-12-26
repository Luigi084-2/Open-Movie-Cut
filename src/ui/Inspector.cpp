// SPDX-License-Identifier: GPL-3.0-or-later
#include "Inspector.h"
#include "CurvesPanel.h"
#include "core/Curves.h"
#include "ObjectPanel.h"
#include "RampEditor.h"
#include "Theme.h"
#include "core/Retime.h"
#include "render/FrameGen.h"
#include "Widgets.h"
#include "core/Edit.h"
#include "render/ColourSpace.h"
#include "render/Layout.h"
#include <QCheckBox>
#include <QColorDialog>
#include <QCoreApplication>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFontComboBox>
#include <QFormLayout>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QStandardItemModel>
#include <cmath>

namespace omc {

QVBoxLayout *Inspector::page(const QString &title)
{
    auto *a = new QScrollArea;
    a->setWidgetResizable(true);
    a->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto *w = new QWidget;
    auto *v = new QVBoxLayout(w);
    v->setContentsMargins(12, 10, 12, 10);
    a->setWidget(w);
    addTab(a, title);
    return v;
}

QWidget *Inspector::group(QVBoxLayout *v, const QString &title, QFormLayout *&form)
{
    auto *w = new QWidget;
    form = new QFormLayout(w);
    form->setContentsMargins(0, 4, 0, 8);
    form->setVerticalSpacing(5);
    form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    form->setHorizontalSpacing(8);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    auto *l = new QLabel(title);
    l->setStyleSheet(QString("color:%1;font-weight:600;").arg(theme::accent.name()));
    form->addRow(l);
    v->addWidget(w);
    return w;
}

void Inspector::change(const QString &name, bool audio, bool all, const ClipFn &fn)
{
    if (m_loading) return;
    const QStringList ids = all ? (audio ? m_audios : m_videos) : QStringList{audio ? m_audio : m_video};
    m_doc->apply(name, [&](Project &p) { for (auto &id : ids) if (auto *c = p.findClip(id)) editAt(*c, std::clamp(m_frame, c->start, c->end() - 1), [&](Clip &k) { fn(k, p); }); }, name + (m_animated ? QString::number(m_frame) : QString()) + ids.join(','));
}

static void dropCurves(Clip &c, const char *group) { for (auto &p : params()) if (!qstrcmp(p.group, group) && qstrcmp(p.id, "volume")) c.curves.erase(p.id); }

QWidget *Inspector::keyed(QWidget *w, const QString &names, bool audio)
{
    auto *box = new QWidget;
    auto *h = new QHBoxLayout(box);
    h->setContentsMargins(0, 0, 0, 0); h->setSpacing(4);
    auto *b = new KeyButton(names.split(','), audio);
    h->addWidget(w, 1); h->addWidget(b);
    bind(b);
    return box;
}

void Inspector::bind(KeyButton *b)
{
    m_keys.push_back(b);
    auto ids = [this, b] { return b->audio ? m_audios : m_videos; };
    auto edit = [this, ids](const QString &name, const std::function<void(Clip &, int64_t)> &fn) {
        const auto list = ids();
        m_doc->apply(name, [&](Project &p) { for (auto &id : list) if (auto *c = p.findClip(id)) fn(*c, std::clamp(m_frame, c->start, c->end() - 1)); });
    };
    connect(b, &KeyButton::toggled, this, [b, edit] {
        const bool remove = b->state() == KeyButton::Key; // several clips: all the same way
        edit(tr("Key"), [&](Clip &c, int64_t f) { for (auto &n : b->params) if (hasKey(c, n, f) == remove) toggleKey(c, n, f); });
    });
    connect(b, &KeyButton::menuRequested, this, [this, b, edit](const QPoint &at) {
        const Clip *c = m_doc->project().findClip(b->audio ? m_audio : m_video);
        const auto i = c ? c->curves.find(b->params.first()) : std::map<QString, Curve>::const_iterator();
        if (!c || i == c->curves.end()) return;
        const int64_t f = std::clamp(m_frame, c->start, c->end() - 1), t = localFrame(*c, f);
        const Curve &k = i->second;
        QMenu m;
        auto go = [&](const QString &name, bool forward) {
            int64_t to = INT64_MIN;
            for (auto &x : k) if (forward ? x.frame > t && (to == INT64_MIN || x.frame < to) : x.frame < t && x.frame > to) to = x.frame;
            auto *a = m.addAction(name, this, [this, to, c0 = c->start, in = c->in] { emit seekRequested(c0 + to - in); });
            a->setEnabled(to != INT64_MIN);
        };
        go(tr("Previous key"), false); go(tr("Next key"), true);
        m.addSeparator();
        Ease now = k.front().ease;
        for (auto &x : k) if (x.frame <= t) now = x.ease;
        addEaseMenu(m, now, [&](Ease e) {
            edit(tr("Movement of the key"), [&](Clip &q, int64_t g) {
                for (auto &n : b->params) if (auto j = q.curves.find(n); j != q.curves.end()) { CurveKey *last = &j->second.front(); for (auto &x : j->second) if (x.frame <= localFrame(q, g)) last = &x; last->ease = e; }
            });
        });
        m.addSeparator();
        m.addAction(tr("Stop animating this setting"), this, [&] { edit(tr("Stop animating this setting"), [&](Clip &q, int64_t g) { for (auto &n : b->params) clearCurve(q, n, g); }); });
        m.exec(at);
    });
}

void Inspector::setFrame(qint64 f)
{
    m_ramp->setFrame(f);
    if (f == m_frame) return;
    m_frame = f;
    if (!m_animated) return;
    if (!m_refresh.isActive()) m_refresh.start();
}

QDoubleSpinBox *Inspector::spin(bool audio, double lo, double hi, double step, int dec, const QString &suffix, const QString &name,
                                std::function<double(const Clip &, const Project &)> get, std::function<void(Clip &, const Project &, double)> set)
{
    auto *s = new QDoubleSpinBox;
    s->setRange(lo, hi); s->setSingleStep(step); s->setDecimals(dec); s->setSuffix(suffix);
    s->setKeyboardTracking(false);
    connect(s, &QDoubleSpinBox::valueChanged, this, [this, audio, name, set](double v) { change(name, audio, false, [&](Clip &c, const Project &p) { set(c, p, v); }); });
    m_bound.push_back({s, audio, std::move(get)});
    return s;
}

ValueSlider *Inspector::slider(QFormLayout *f, bool audio, const QString &name, double lo, double hi, double def, int dec, const QString &suffix,
                               std::function<double(const Clip &)> get, std::function<void(Clip &, double)> set, const char *param)
{
    auto *s = new ValueSlider(lo, hi, def, dec, suffix);
    f->addRow(name, param ? keyed(s, param, audio) : s);
    connect(s, &ValueSlider::changed, this, [this, audio, name, set](double v) { change(name, audio, true, [&](Clip &c, const Project &) { set(c, v); }); });
    m_sliders.push_back({s, audio, std::move(get)});
    return s;
}

QCheckBox *Inspector::check(QFormLayout *f, const QString &name, std::function<bool(const Clip &)> get, std::function<void(Clip &, bool)> set)
{
    auto *b = new QCheckBox(name);
    f->addRow(b);
    connect(b, &QCheckBox::toggled, this, [this, name, set](bool on) { change(name, false, true, [&](Clip &c, auto &) { set(c, on); }); });
    m_loaders.push_back([b, get](const Clip &c) { b->setChecked(get(c)); });
    return b;
}

QPushButton *Inspector::colour(QFormLayout *f, const QString &name, std::function<QColor(const Clip &)> get, std::function<void(Clip &, QColor)> set)
{
    auto *b = new QPushButton;
    f->addRow(name, b);
    connect(b, &QPushButton::clicked, this, [this, name, get, set] {
        const Clip *c = m_doc->project().findClip(m_video);
        if (!c) return;
        const QColor x = QColorDialog::getColor(get(*c), this, name, QColorDialog::ShowAlphaChannel);
        if (x.isValid()) change(name, false, true, [&](Clip &k, auto &) { set(k, x); });
    });
    m_loaders.push_back([b, get](const Clip &c) { QPixmap px(40, 16); px.fill(get(c)); b->setIcon(px); b->setIconSize(px.size()); });
    return b;
}

QComboBox *Inspector::choice(QFormLayout *f, const QString &name, const QStringList &items, std::function<int(const Clip &)> get, std::function<void(Clip &, int)> set)
{
    auto *b = new QComboBox;
    b->addItems(items); b->setMinimumContentsLength(8); b->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    f->addRow(name, b);
    connect(b, &QComboBox::activated, this, [this, name, set](int i) { change(name, false, true, [&](Clip &c, auto &) { set(c, i); }); });
    m_loaders.push_back([b, get](const Clip &c) { b->setCurrentIndex(get(c)); });
    return b;
}

void Inspector::only(QFormLayout *f, std::function<bool(const Clip &)> shown) { m_rows.push_back({f, f->rowCount() - 1, std::move(shown)}); }

void Inspector::buildText()
{
    auto *v = m_picturePage;
    QFormLayout *f;
    const auto text = [](const Clip &c) { return c.kind == ClipKind::Title; };
    m_lookGroup = group(v, tr("Look of the text"), f); m_lookForm = f;
    m_textPreset = new QComboBox;
    m_textPreset->addItem(tr("Ready-made style…"));
    for (auto &t : textPresets()) m_textPreset->addItem(styleText(t.name), t.id);
    f->addRow(m_textPreset);
    connect(m_textPreset, &QComboBox::activated, this, [this, text](int i) { if (i > 0) change(tr("Text style"), false, true, [&](Clip &c, auto &) { if (text(c)) applyText(c, m_textPreset->itemData(i).toString()); }); load(); });
#define S(field, k) [](const Clip &c) { return c.style.field * k; }, [](Clip &c, double x) { c.style.field = x / k; }
#define V(field) [](const Clip &c) { return c.style.field; }, [](Clip &c, auto x) { c.style.field = x; }
    choice(f, tr("Alignment"), {tr("Left"), tr("Centre"), tr("Right")}, V(align));
    check(f, tr("Italic"), V(italic));
    slider(f, false, tr("Letter spacing"), -20, 200, 0, 0, " %", S(tracking, 100.0), "tracking");
    slider(f, false, tr("Line spacing"), 50, 250, 100, 0, " %", S(leading, 100.0), "leading");
    slider(f, false, tr("Outline"), 0, 30, 0, 1, " %", S(outline, 100.0), "outline");
    colour(f, tr("Outline colour"), V(outlineColour)); only(f, [](const Clip &c) { return c.style.outline > 0 || c.curves.count("outline"); });
    check(f, tr("Gradient"), V(gradient));
    const auto gradient = [](const Clip &c) { return c.style.gradient; };
    colour(f, tr("Second colour"), V(colour2)); only(f, gradient);
    slider(f, false, tr("Angle"), 0, 360, 90, 0, " °", S(angle, 1.0)); only(f, gradient);
    check(f, tr("Banner behind the text"), V(box));
    const auto box = [](const Clip &c) { return c.style.box; };
    colour(f, tr("Banner colour"), V(boxColour)); only(f, box);
    slider(f, false, tr("Margin"), 0, 200, 35, 0, " %", S(boxPad, 100.0)); only(f, box);
    slider(f, false, tr("Rounded corners"), 0, 100, 20, 0, " %", S(boxRound, 100.0)); only(f, box);
#undef S
#undef V
    m_motionGroup = group(v, tr("Movement of the text"), f);
    auto moves = [&](const QString &name, bool loop, QString TextMotion::*field) {
        QStringList names{tr("None")}, ids{""};
        for (auto &m : textMoves()) if (m.loop == loop) { names << styleText(m.name); ids << m.id; }
        choice(f, name, names, [=](const Clip &c) { return int(std::max<qsizetype>(0, ids.indexOf(c.motion.*field))); }, [=](Clip &c, int i) { c.motion.*field = ids[i]; });
    };
    moves(tr("Coming in"), false, &TextMotion::in); moves(tr("Going out"), false, &TextMotion::out); moves(tr("All along"), true, &TextMotion::loop);
    const auto any = [](const Clip &c) { return c.motion.any(); };
    choice(f, tr("Piece by piece"), {tr("Letter by letter"), tr("Word by word"), tr("Line by line"), tr("All together")}, [](const Clip &c) { return c.motion.by; }, [](Clip &c, int i) { c.motion.by = i; }); only(f, any);
    slider(f, false, tr("Duration"), .1, 10, 1, 1, " s", [](const Clip &c) { return c.motion.time; }, [](Clip &c, double x) { c.motion.time = x; }); only(f, [](const Clip &c) { return !c.motion.in.isEmpty() || !c.motion.out.isEmpty(); });
    slider(f, false, tr("Strength"), 0, 100, 50, 0, " %", [](const Clip &c) { return c.motion.strength * 100; }, [](Clip &c, double x) { c.motion.strength = x / 100; }); only(f, [](const Clip &c) { return !c.motion.loop.isEmpty(); });
}

void Inspector::buildShape()
{
    auto *v = m_picturePage;
    QFormLayout *f;
    m_shapeGroup = group(v, tr("Shape"), f); m_shapeForm = f;
#define S(field, k) [](const Clip &c) { return (c.shape ? c.shape->field : Shape().field) * k; }, [](Clip &c, double x) { if (c.shape) c.shape.edit([&](Shape &s) { s.field = x / k; }); }
#define V(field) [](const Clip &c) { return c.shape ? c.shape->field : Shape().field; }, [](Clip &c, auto x) { if (c.shape) c.shape.edit([&](Shape &s) { s.field = x; }); }
#define ONLY(test) only(f, [](const Clip &c) { if (!c.shape) return false; const Shape &s = *c.shape; return test; })
    QStringList kinds;
    for (int i = 0; i <= int(ShapeKind::Free); ++i) kinds << shapeName(ShapeKind(i));
    auto *kind = choice(f, tr("Kind"), kinds, [](const Clip &c) { return c.shape ? int(c.shape->kind) : 0; }, [](Clip &c, int i) {
        if (!c.shape) return;
        c.shape.edit([&](Shape &s) {
            s.kind = ShapeKind(i);
            if (s.kind == ShapeKind::Free && s.points.size() < 2) s.points = {{-1, 1}, {-1, -1}, {1, -1}, {1, 1}};
            if (s.open() && s.stroke <= 0) s.stroke = .012;
            if (!s.open() && s.fill == ShapeFill::None && s.stroke <= 0) s.fill = ShapeFill::Plain;
            if (s.kind != ShapeKind::Line && s.h < .01) s.h = s.w * .6;
        });
    });
    Q_UNUSED(kind);
    slider(f, false, tr("Width"), .5, 250, 40, 1, " %", S(w, 100.0), "sW");
    slider(f, false, tr("Height"), .5, 250, 40, 1, " %", S(h, 100.0), "sH"); ONLY(s.kind != ShapeKind::Line);
    slider(f, false, tr("Rounded corners"), 0, 100, 0, 0, " %", S(round, 100.0), "sRound"); ONLY(s.kind == ShapeKind::Rectangle || s.kind == ShapeKind::Polygon || s.kind == ShapeKind::Star || s.kind == ShapeKind::Bubble);
    slider(f, false, tr("Number of sides"), 3, 24, 5, 0, "", [](const Clip &c) { return double(c.shape ? c.shape->sides : 5); }, [](Clip &c, double x) { if (c.shape) c.shape.edit([&](Shape &s) { s.sides = int(std::lround(x)); }); }); ONLY(s.kind == ShapeKind::Polygon || s.kind == ShapeKind::Star);
    slider(f, false, tr("Points of the star"), 5, 100, 45, 0, " %", S(inner, 100.0), "sInner"); ONLY(s.kind == ShapeKind::Star);
    check(f, tr("Curved line"), V(curved)); ONLY(s.kind == ShapeKind::Free);
    check(f, tr("Closed line"), V(closed)); ONLY(s.kind == ShapeKind::Free);
    choice(f, tr("Filling"), {tr("None"), tr("One colour"), tr("Gradient"), tr("Round gradient")}, [](const Clip &c) { return c.shape ? int(c.shape->fill) : 0; }, [](Clip &c, int i) { if (c.shape) c.shape.edit([&](Shape &s) { s.fill = ShapeFill(i); if (!i && s.stroke <= 0) s.stroke = .012; }); }); ONLY(!s.open());
    colour(f, tr("Colour"), V(colour)); ONLY(!s.open() && s.fill != ShapeFill::None);
    colour(f, tr("Second colour"), V(colour2)); ONLY(!s.open() && int(s.fill) > 1);
    slider(f, false, tr("Angle"), 0, 360, 90, 0, " °", S(angle, 1.0), "sAngle"); ONLY(!s.open() && s.fill == ShapeFill::Linear);
    slider(f, false, tr("Outline"), 0, 20, 0, 1, " %", S(stroke, 100.0), "sStroke");
    const char *line = "sStroke";
    auto lined = [line](const Clip &c) { return c.shape && (c.shape->stroke > 0 || c.curves.count(line)); };
    colour(f, tr("Outline colour"), V(strokeColour)); only(f, lined);
    slider(f, false, tr("Dashes"), 0, 20, 0, 1, "", S(dash, 1.0)); only(f, lined);
    slider(f, false, tr("Drawn from"), 0, 100, 0, 0, " %", S(from, 100.0), "sFrom"); only(f, lined);
    slider(f, false, tr("Drawn up to"), 0, 100, 100, 0, " %", S(to, 100.0), "sTo"); only(f, lined);
    slider(f, false, tr("Shift along the outline"), -100, 100, 0, 0, " %", S(shift, 100.0), "sShift"); only(f, lined);
    check(f, tr("Arrow head"), V(head)); ONLY(s.open());
    check(f, tr("Shadow"), V(shadow));
#undef S
#undef V
#undef ONLY
}

Inspector::Inspector(Document *d, QWidget *parent) : QTabWidget(parent), m_doc(d)
{
    setDocumentMode(true);
    setMinimumWidth(286);
    buildPicture(); buildColour(); buildSound(); buildTracking();
    auto *v = m_objectPage = page(tr("3D"));
    m_object = new ObjectPanel(d);
    v->addWidget(m_object); v->addStretch();
    setTabVisible(Object, false);
    connect(d, &Document::changed, this, &Inspector::load);
    m_refresh.setSingleShot(true); m_refresh.setInterval(60);
    connect(&m_refresh, &QTimer::timeout, this, &Inspector::load);
    load();
}

void Inspector::buildPicture()
{
    auto *v = m_picturePage = page(tr("Picture"));
    m_name = new QLabel; m_name->setStyleSheet("font-weight:600;");
    m_empty = new QLabel(tr("Select a clip in the timeline to change its settings."));
    m_empty->setWordWrap(true); m_empty->setStyleSheet(QString("color:%1;").arg(theme::dim.name()));
    v->addWidget(m_name); v->addWidget(m_empty);
    QFormLayout *f;
    m_titleGroup = group(v, tr("Text"), f);
    m_text = new QPlainTextEdit; m_text->setFixedHeight(76); m_text->setTabChangesFocus(true);
    m_font = new QFontComboBox; m_font->setMinimumWidth(80);
    m_color = new QPushButton;
    m_bold = new QCheckBox(tr("Bold")); m_shadow = new QCheckBox(tr("Shadow"));
    f->addRow(m_text);
    f->addRow(tr("Font"), m_font);
    f->addRow(tr("Size"), keyed(spin(false, 1, 100, 0.5, 1, " %", tr("Text size"), [](auto &c, auto &) { return c.textSize * 100; }, [](Clip &c, auto &, double x) { c.textSize = x / 100; }), "textSize"));
    f->addRow(tr("Colour"), m_color);
    f->addRow(m_bold, m_shadow);
    connect(m_text, &QPlainTextEdit::textChanged, this, [this] { change(tr("Edit text"), false, false, [&](Clip &c, auto &) { if (c.kind == ClipKind::Title) c.text = m_text->toPlainText(); }); });
    connect(m_font, &QFontComboBox::currentFontChanged, this, [this](const QFont &x) { change(tr("Font"), false, false, [&](Clip &c, auto &) { c.font = x.family(); }); });
    connect(m_bold, &QCheckBox::toggled, this, [this](bool b) { change(tr("Bold"), false, false, [&](Clip &c, auto &) { c.bold = b; }); });
    connect(m_shadow, &QCheckBox::toggled, this, [this](bool b) { change(tr("Shadow"), false, false, [&](Clip &c, auto &) { c.shadow = b; }); });
    connect(m_color, &QPushButton::clicked, this, [this] {
        const Clip *c = m_doc->project().findClip(m_video);
        if (!c) return;
        const QColor x = QColorDialog::getColor(c->color, this, tr("Text colour"), QColorDialog::ShowAlphaChannel);
        if (x.isValid()) change(tr("Colour"), false, false, [&](Clip &k, auto &) { k.color = x; });
    });

    buildText(); buildShape();

    m_pictureGroup = group(v, tr("Picture"), f);
    m_pictureForm = f;
    f->addRow(tr("Opacity"), keyed(spin(false, 0, 100, 5, 0, " %", tr("Opacity"), [](auto &c, auto &) { return c.opacity * 100; }, [](Clip &c, auto &, double x) { c.opacity = x / 100; }), "opacity"));
    f->addRow(tr("Scale"), keyed(spin(false, 1, 2000, 5, 1, " %", tr("Scale"), [](auto &c, auto &) { return c.scale * 100; }, [](Clip &c, auto &, double x) { c.scale = x / 100; }), "scale"));
    f->addRow(tr("Position X"), keyed(spin(false, -20000, 20000, 10, 0, " px", tr("Position X"), [](auto &c, auto &p) { return c.x * p.width; }, [](Clip &c, auto &p, double x) { c.x = x / p.width; }), "x"));
    f->addRow(tr("Position Y"), keyed(spin(false, -20000, 20000, 10, 0, " px", tr("Position Y"), [](auto &c, auto &p) { return c.y * p.height; }, [](Clip &c, auto &p, double x) { c.y = x / p.height; }), "y"));
    f->addRow(tr("Rotation"), keyed(spin(false, -3600, 3600, 1, 1, " °", tr("Rotation"), [](auto &c, auto &) { return c.rotation; }, [](Clip &c, auto &, double x) { c.rotation = x; }), "rotation"));
    m_blend = new QComboBox;
    const char *kind = nullptr;
    for (auto &b : blendDefs()) { if (kind && qstrcmp(kind, b.group)) m_blend->insertSeparator(m_blend->count()); kind = b.group; m_blend->addItem(styleText(b.name), int(b.mode)); }
    m_blend->setMaxVisibleItems(30);
    m_blend->setToolTip(tr("How the picture mixes with what is below. Screen and Add: fire, smoke, light on black. Multiply: paper, shadows."));
    f->addRow(tr("Blending"), m_blend);
    connect(m_blend, &QComboBox::activated, this, [this] { change(tr("Blending"), false, true, [&](Clip &c, auto &) { c.blend = Blend(m_blend->currentData().toInt()); }); });
    m_matte = new QComboBox;
    m_matte->addItems({tr("Nothing"), tr("Shape of the clip above"), tr("Outside the clip above"), tr("Light of the clip above"), tr("Dark of the clip above")});
    m_matte->setMinimumContentsLength(8); m_matte->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_matte->setToolTip(tr("The clip on the track just above becomes a stencil and is not shown itself: a video inside a title, for example."));
    f->addRow(tr("Cut out by"), m_matte);
    connect(m_matte, &QComboBox::activated, this, [this](int i) { change(tr("Cut out by"), false, true, [&](Clip &c, auto &) { c.matte = Matte(i); }); });
    auto *reset = new QPushButton(tr("Reset picture"));
    f->addRow(reset);
    connect(reset, &QPushButton::clicked, this, [this] { change(tr("Reset picture"), false, true, [](Clip &c, auto &) { for (auto *k : {"x", "y", "rotation", "scale", "opacity"}) c.curves.erase(k); c.x = c.y = c.rotation = 0; c.scale = c.opacity = 1; c.blend = Blend::Normal; c.matte = Matte::None; }); });

    m_particleGroup = group(v, tr("Particles"), f);
    m_particleKind = new QComboBox;
    for (auto &k : particlePresets()) m_particleKind->addItem(effectText(k.name), k.id);
    f->addRow(tr("Kind"), m_particleKind);
    connect(m_particleKind, &QComboBox::activated, this, [this](int i) {
        change(tr("Particles"), false, true, [&](Clip &c, auto &) { if (!c.particles) return; dropCurves(c, "Particles"); const auto &k = particlePresets()[size_t(i)]; c.particles.set(k.p); if (c.followId.isEmpty() && !c.curves.count("x") && !c.curves.count("y")) { c.x = k.x; c.y = k.y; } });
    });
#define K(field, k) [](const Clip &c) { return (c.particles ? c.particles->field : Particles().field) * k; }, [](Clip &c, double x) { if (c.particles) c.particles.edit([&](Particles &p) { p.field = x / k; }); }
    slider(f, false, tr("Quantity"), 0, 1000, 60, 0, "", K(rate, 1.0), "pRate");
    slider(f, false, tr("Size"), 0.1, 100, 2, 1, " %", K(size, 100.0), "pSize");
    slider(f, false, tr("Lifetime"), 0.1, 20, 2, 1, " s", K(life, 1.0), "pLife");
    slider(f, false, tr("Speed"), 0, 300, 30, 0, " %", K(speed, 100.0), "pSpeed");
    slider(f, false, tr("Direction"), -360, 360, 90, 0, " °", K(angle, 1.0), "pAngle");
    slider(f, false, tr("Spread"), 0, 360, 40, 0, " °", K(spread, 1.0), "pSpread");
    slider(f, false, tr("Gravity"), -200, 200, 0, 0, " %", K(gravity, 100.0), "pGravity");
    slider(f, false, tr("Wind"), -200, 200, 0, 0, " %", K(wind, 100.0), "pWind");
    slider(f, false, tr("Turbulence"), 0, 100, 0, 0, " %", K(turbulence, 100.0), "pTurbulence");
    slider(f, false, tr("Emitter width"), 0, 200, 0, 0, " %", K(w, 100.0), "pW");
    slider(f, false, tr("Emitter height"), 0, 200, 0, 0, " %", K(h, 100.0), "pH");
    slider(f, false, tr("Opacity"), 0, 100, 100, 0, " %", K(opacity, 100.0), "pOpacity");
    slider(f, false, tr("Light"), 0, 100, 0, 0, " %", K(additive, 100.0));
    slider(f, false, tr("Varied colours"), 0, 100, 0, 0, " %", K(colourVar, 100.0));
#undef K
    auto *cr = new QHBoxLayout;
    for (int i = 0; i < 3; ++i) {
        auto *b = m_particleColour[i] = new QPushButton; b->setStyleSheet("padding:4px;");
        b->setToolTip(i == 0 ? tr("Colour at birth") : i == 1 ? tr("Colour half way") : tr("Colour at the end"));
        cr->addWidget(b);
        connect(b, &QPushButton::clicked, this, [this, i] {
            const Clip *c = m_doc->project().findClip(m_video);
            if (!c || !c->particles) return;
            const QColor x = QColorDialog::getColor(QColor(QRgb(c->particles->colours[size_t(i)])), this, tr("Colour"));
            if (x.isValid()) change(tr("Colour"), false, true, [&](Clip &k, auto &) { if (k.particles) k.particles.edit([&](Particles &p) { p.colours[size_t(i)] = int(x.rgb() & 0xffffff); }); });
        });
    }
    f->addRow(tr("Colours"), cr);
    m_particleWarm = new QCheckBox(tr("Already there at the start"));
    auto *again = new QPushButton(tr("Another draw"));
    f->addRow(m_particleWarm); f->addRow(again);
    connect(m_particleWarm, &QCheckBox::toggled, this, [this](bool b) { change(tr("Particles"), false, true, [&](Clip &c, auto &) { if (c.particles) c.particles.edit([&](Particles &p) { p.warm = b; }); }); });
    connect(again, &QPushButton::clicked, this, [this] { change(tr("Another draw"), false, true, [&](Clip &c, auto &) { if (c.particles) c.particles.edit([](Particles &p) { ++p.seed; }); }); });

    v->removeWidget(m_particleGroup); v->insertWidget(v->indexOf(m_pictureGroup), m_particleGroup);

    m_fxGroup = group(v, tr("Effects"), f);
#define X(field) [](const Clip &c) { return c.fx.field * 100; }, [](Clip &c, double x) { c.fx.field = x / 100; }, #field
    slider(f, false, tr("Blur"), 0, 100, 0, 0, " %", X(blur));
    slider(f, false, tr("Glow"), 0, 100, 0, 0, " %", X(glow));
    slider(f, false, tr("Colour fringes"), 0, 100, 0, 0, " %", X(aberration));
    slider(f, false, tr("Pixels"), 0, 100, 0, 0, " %", X(pixels));
    slider(f, false, tr("Glitch"), 0, 100, 0, 0, " %", X(glitch));
    slider(f, false, tr("Waves"), 0, 100, 0, 0, " %", X(wave));
#undef X

    m_speedGroup = group(v, tr("Speed"), f);
    m_speed = new QDoubleSpinBox;
    m_speed->setRange(kMinSpeed * 100, kMaxSpeed * 100); m_speed->setDecimals(1); m_speed->setSingleStep(5); m_speed->setSuffix(" %"); m_speed->setKeyboardTracking(false);
    m_speed->setToolTip(tr("50 %: twice as slow. What follows in the timeline moves along."));
    m_fill = new QComboBox;
    m_fill->addItem(tr("Repeat the previous one")); m_fill->addItem(tr("Mix both neighbours")); m_fill->addItem(tr("Generate them (smooth)"));
    m_fill->setMinimumContentsLength(8); m_fill->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_fill->setToolTip(tr("In slow motion, or when the project has more pictures per second than the file.\nGenerated: every movement is followed and the pictures in between are drawn."));
    if (!FrameGen::available()) if (auto *im = qobject_cast<QStandardItemModel *>(m_fill->model())) im->item(2)->setEnabled(false);
    m_pitch = new QCheckBox(tr("Keep the pitch of the sound"));
    m_speedNote = new QLabel; m_speedNote->setWordWrap(true); m_speedNote->setStyleSheet(QString("color:%1;").arg(theme::dim.name()));
    m_speedForm = f;
    f->addRow(tr("Speed"), m_speed);
    m_ramps = new QComboBox;
    for (auto &k : rampPresets()) m_ramps->addItem(rampText(k.name), k.id);
    m_ramps->addItem(tr("Drawn by hand")); m_ramps->setMinimumContentsLength(8); m_ramps->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_ramps->setToolTip(tr("Speeds up and slows down inside the clip."));
    f->addRow(tr("Variable speed"), m_ramps);
    connect(m_ramps, &QComboBox::activated, this, [this](int i) {
        if (i < int(rampPresets().size())) setRamp(m_ramps->itemData(i).toString()); else load();
    });
    m_ramp = new RampEditor(m_doc);
    f->addRow(m_ramp);
    connect(m_ramp, &RampEditor::seekRequested, this, &Inspector::seekRequested);
    m_mirror = new QCheckBox(tr("Play backwards"));
    f->addRow(m_mirror);
    connect(m_mirror, &QCheckBox::toggled, this, [this] { if (!m_loading) playBackwards(); });
    f->addRow(tr("Missing pictures"), m_fill); f->addRow(m_pitch); f->addRow(m_speedNote);
    connect(m_speed, &QDoubleSpinBox::valueChanged, this, [this](double x) { if (!m_loading) setSpeed(x / 100); });
    connect(m_fill, &QComboBox::activated, this, [this](int i) { change(tr("Missing pictures"), false, true, [&](Clip &c, auto &) { c.fill = Fill(i); }); });
    connect(m_pitch, &QCheckBox::toggled, this, [this](bool b) {
        if (m_loading) return;
        const auto ids = edit::withLinked(m_doc->project(), m_ids);
        m_doc->apply(tr("Keep the pitch of the sound"), [&](Project &p) { for (auto &id : ids) if (auto *c = p.findClip(id)) c->keepPitch = b; });
    });

    m_followGroup = group(v, tr("Attached to an object"), f);
    m_follow = new QComboBox;
    m_followScale = new QCheckBox(tr("Follow its size")); m_followRotation = new QCheckBox(tr("Follow its rotation"));
    f->addRow(m_follow); f->addRow(m_followScale); f->addRow(m_followRotation);
    connect(m_follow, &QComboBox::activated, this, [this] { change(tr("Attach to an object"), false, false, [&](Clip &c, auto &) { c.followId = m_follow->currentData().toString(); }); });
    connect(m_followScale, &QCheckBox::toggled, this, [this](bool b) { change(tr("Follow its size"), false, false, [&](Clip &c, auto &) { c.followScale = b; }); });
    connect(m_followRotation, &QCheckBox::toggled, this, [this](bool b) { change(tr("Follow its rotation"), false, false, [&](Clip &c, auto &) { c.followRotation = b; }); });

    m_transitionGroup = group(v, tr("Transition at the start"), f);
    m_transition = new QComboBox;
    m_transition->addItem(tr("None"), "");
    for (auto &d : transitionDefs()) m_transition->addItem(effectText(d.group) + " · " + effectText(d.name), d.id);
    m_transition->setMinimumContentsLength(12); m_transition->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_transitionLength = new QDoubleSpinBox;
    m_transitionLength->setRange(0.1, 20); m_transitionLength->setSingleStep(0.1); m_transitionLength->setSuffix(" s"); m_transitionLength->setKeyboardTracking(false);
    f->addRow(m_transition); f->addRow(tr("Duration"), m_transitionLength);
    auto apply = [this] { if (!m_loading) m_doc->apply(tr("Transition"), [&](Project &p) { edit::setTransition(p, m_video, edit::Edge::Left, m_transition->currentData().toString(), p.toFrames(m_transitionLength->value())); }, "transition" + m_video); };
    connect(m_transition, &QComboBox::activated, this, apply);
    connect(m_transitionLength, &QDoubleSpinBox::valueChanged, this, apply);

    m_fadeGroup = group(v, tr("Fades"), f);
    f->addRow(tr("Fade in"), spin(false, 0, 3600, 0.1, 2, " s", tr("Fade in"), [](auto &c, auto &p) { return p.toSeconds(c.fadeIn); }, [](Clip &c, auto &p, double x) { c.fadeIn = std::clamp<int64_t>(std::llround(x * p.fps.value()), 0, c.length - c.fadeOut); }));
    f->addRow(tr("Fade out"), spin(false, 0, 3600, 0.1, 2, " s", tr("Fade out"), [](auto &c, auto &p) { return p.toSeconds(c.fadeOut); }, [](Clip &c, auto &p, double x) { c.fadeOut = std::clamp<int64_t>(std::llround(x * p.fps.value()), 0, c.length - c.fadeIn); }));
    v->addStretch();
}

void Inspector::buildColour()
{
    auto *outer = page(tr("Colours"));
    m_scopes = new Scopes;
    outer->addWidget(m_scopes);
    m_colourContent = new QWidget;
    auto *v = new QVBoxLayout(m_colourContent);
    v->setContentsMargins(0, 0, 0, 0);
    outer->addWidget(m_colourContent);
    outer->addStretch();

    QFormLayout *f;
    group(v, tr("Colours of the file"), f);
    m_source = new QComboBox;
    for (auto &c : sourceColours()) m_source->addItem(QCoreApplication::translate("SourceColour", c.name), c.id);
    m_source->setMinimumContentsLength(12); m_source->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_source->setToolTip(tr("Films shot in LOG look grey and flat: choose the profile of the camera to get true colours. HDR is recognised by itself."));
    f->addRow(m_source);
    connect(m_source, &QComboBox::activated, this, [this] {
        const QString id = m_source->currentData().toString();
        m_doc->apply(tr("Colours of the file"), [&](Project &p) {
            for (auto &v : m_videos) if (const Clip *c = p.findClip(v)) for (auto &m : p.media) if (m.id == c->mediaId) m.colour = id;
        });
    });

    auto *row = new QHBoxLayout;
    auto *autoB = new QPushButton(tr("Auto")), *copy = new QPushButton(tr("Copy")), *paste = new QPushButton(tr("Paste")), *reset = new QPushButton(tr("Reset"));
    autoB->setToolTip(tr("Balance white, light and contrast from the current picture"));
    for (auto *b : {autoB, copy, paste, reset}) { b->setStyleSheet("padding:5px 4px;"); row->addWidget(b); }
    v->addLayout(row);
    auto clip = std::make_shared<Grade>();
    connect(autoB, &QPushButton::clicked, this, [this] { if (!m_video.isEmpty()) emit autoColourRequested(m_video); });
    connect(copy, &QPushButton::clicked, this, [this, clip] { if (auto *c = m_doc->project().findClip(m_video)) *clip = c->grade; });
    connect(paste, &QPushButton::clicked, this, [this, clip] { change(tr("Paste the colours"), false, true, [&](Clip &c, auto &) { c.grade = *clip; }); });
    connect(reset, &QPushButton::clicked, this, [this] { change(tr("Reset the colours"), false, true, [](Clip &c, auto &) { dropCurves(c, "Colours"); c.grade = {}; }); });

    auto *wheels = new QHBoxLayout;
    wheels->setSpacing(4);
    const QString names[3] = {tr("Shadows"), tr("Midtones"), tr("Highlights")};
    for (int i = 0; i < 3; ++i) {
        m_wheels[i] = new ColourWheel(names[i]);
        static const char *ids[3] = {"liftR,liftG,liftB", "gammaR,gammaG,gammaB", "gainR,gainG,gainB"};
        auto *key = new KeyButton(QString(ids[i]).split(','), false, m_wheels[i]);
        key->move(2, 0); bind(key);
        wheels->addWidget(m_wheels[i]);
        connect(m_wheels[i], &ColourWheel::changed, this, [this, i, n = names[i]](double x, double y, double l) {
            Rgb o; ColourWheel::toOffset(x, y, o);
            change(n, false, true, [&](Clip &c, auto &) {
                for (size_t k = 0; k < 3; ++k) {
                    if (i == 0) c.grade.lift[k] = std::clamp(o[k] * 0.22 + l * 0.3, -1.0, 1.0);
                    else if (i == 1) c.grade.gamma[k] = std::exp(o[k] * 0.45 + l * 0.9);
                    else c.grade.gain[k] = std::exp(o[k] * 0.35 + l * 0.7);
                }
            });
        });
    }
    v->addLayout(wheels);
    group(v, tr("Light"), f);
#define G(field) [](const Clip &c) { return c.grade.field * 100; }, [](Clip &c, double x) { c.grade.field = x / 100; }, #field
    slider(f, false, tr("Exposure"), -4, 4, 0, 2, "", [](const Clip &c) { return c.grade.exposure; }, [](Clip &c, double x) { c.grade.exposure = x; }, "exposure");
    slider(f, false, tr("Contrast"), -100, 100, 0, 0, "", G(contrast));
    slider(f, false, tr("Highlights"), -100, 100, 0, 0, "", G(highlights));
    slider(f, false, tr("Shadows"), -100, 100, 0, 0, "", G(shadows));
    slider(f, false, tr("Whites"), -100, 100, 0, 0, "", G(whites));
    slider(f, false, tr("Blacks"), -100, 100, 0, 0, "", G(blacks));
    group(v, tr("Colour"), f);
    slider(f, false, tr("Temperature"), -100, 100, 0, 0, "", G(temperature));
    slider(f, false, tr("Tint"), -100, 100, 0, 0, "", G(tint));
    slider(f, false, tr("Saturation"), 0, 200, 100, 0, " %", G(saturation));
    slider(f, false, tr("Vibrance"), -100, 100, 0, 0, "", G(vibrance));
    slider(f, false, tr("Hue"), -180, 180, 0, 0, " °", [](const Clip &c) { return c.grade.hue; }, [](Clip &c, double x) { c.grade.hue = x; }, "hue");
    group(v, tr("Finish"), f);
    slider(f, false, tr("Noise reduction"), 0, 100, 0, 0, "", G(denoise));
    slider(f, false, tr("Sharpness"), -100, 100, 0, 0, "", G(sharpen));
    slider(f, false, tr("Vignette"), -100, 100, 0, 0, "", G(vignette));
    slider(f, false, tr("Film grain"), 0, 100, 0, 0, "", G(grain));
    group(v, tr("Mask"), f);
    m_maskShape = new QComboBox; m_maskShape->addItem(tr("None")); m_maskShape->addItem(tr("Rectangle")); m_maskShape->addItem(tr("Ellipse")); m_maskShape->addItem(tr("Drawn by hand…"));
    m_maskShape->setToolTip(tr("Pull its handles over the picture: centre, sides and rotation"));
    m_maskMode = new QComboBox; m_maskMode->addItem(tr("Change the colours inside only")); m_maskMode->addItem(tr("Cut the picture out"));
    m_maskMode->setMinimumContentsLength(8); m_maskMode->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_maskFollow = new QComboBox;
    m_maskInvert = new QCheckBox(tr("Invert"));
    m_maskCurved = new QCheckBox(tr("Curved outline"));
    connect(m_maskCurved, &QCheckBox::toggled, this, [this](bool b) { change(tr("Mask"), false, true, [&](Clip &c, auto &) { c.mask.curved = b; }); });
    auto *place = keyed(m_maskShape, "maskX,maskY,maskW,maskH,maskRotation");
    f->addRow(tr("Shape"), place); f->addRow(tr("Effect"), m_maskMode);
    slider(f, false, tr("Soft edge"), 0, 100, 15, 0, " %", [](const Clip &c) { return c.mask.feather * 100; }, [](Clip &c, double x) { c.mask.feather = x / 100; }, "maskFeather");
    f->addRow(tr("Follows"), m_maskFollow); f->addRow(m_maskInvert); f->addRow(m_maskCurved);
    connect(m_maskShape, &QComboBox::activated, this, [this](int i) {
        if (i == int(MaskShape::Free)) { load(); emit drawMaskRequested(); return; }
        change(tr("Mask"), false, true, [&](Clip &c, auto &) { c.mask.shape = MaskShape(i); });
    });
    connect(m_maskMode, &QComboBox::activated, this, [this](int i) { change(tr("Mask"), false, true, [&](Clip &c, auto &) { c.mask.colourOnly = i == 0; }); });
    connect(m_maskInvert, &QCheckBox::toggled, this, [this](bool b) { change(tr("Mask"), false, true, [&](Clip &c, auto &) { c.mask.invert = b; }); });
    connect(m_maskFollow, &QComboBox::activated, this, [this] { change(tr("Mask"), false, false, [&](Clip &c, auto &) { c.mask.followId = m_maskFollow->currentData().toString(); }); });
    group(v, tr("Green screen"), f);
    m_key = new QCheckBox(tr("Remove the background")); m_keyColour = new QPushButton;
    f->addRow(m_key);
    choice(f, tr("Remove"), {tr("A colour (green, blue…)"), tr("What is dark"), tr("What is light")}, [](const Clip &c) { return c.key.mode; }, [](Clip &c, int i) { c.key.mode = i; });
    f->addRow(tr("Background colour"), m_keyColour); only(f, [](const Clip &c) { return !c.key.mode; });
    slider(f, false, tr("Strength"), 0, 100, 18, 0, " %", [](const Clip &c) { return c.key.tolerance * 100; }, [](Clip &c, double x) { c.key.tolerance = x / 100; }, "keyTolerance");
    slider(f, false, tr("Soft edge"), 0, 100, 8, 0, " %", [](const Clip &c) { return c.key.softness * 100; }, [](Clip &c, double x) { c.key.softness = x / 100; }, "keySoftness");
    slider(f, false, tr("Colour cast"), 0, 100, 70, 0, " %", [](const Clip &c) { return c.key.spill * 100; }, [](Clip &c, double x) { c.key.spill = x / 100; }, "keySpill"); only(f, [](const Clip &c) { return !c.key.mode; });
    slider(f, false, tr("Clean the background"), 0, 95, 0, 0, " %", [](const Clip &c) { return c.key.black * 100; }, [](Clip &c, double x) { c.key.black = x / 100; c.key.white = std::max(c.key.white, c.key.black + .02); }, "keyBlack");
    slider(f, false, tr("Fill the subject"), 0, 95, 0, 0, " %", [](const Clip &c) { return 100 - c.key.white * 100; }, [](Clip &c, double x) { c.key.white = std::max(1 - x / 100, c.key.black + .02); }, "keyWhite");
    slider(f, false, tr("Tighten"), -100, 100, 0, 0, "", [](const Clip &c) { return c.key.choke * 100; }, [](Clip &c, double x) { c.key.choke = x / 100; }, "keyChoke");
    slider(f, false, tr("Soften"), 0, 100, 0, 0, " %", [](const Clip &c) { return c.key.edge * 100; }, [](Clip &c, double x) { c.key.edge = x / 100; }, "keyEdge");
    check(f, tr("Show the outline in black and white"), [](const Clip &c) { return c.key.show; }, [](Clip &c, bool b) { c.key.show = b; })->setToolTip(tr("White is kept, black is removed. Only here: never in the exported film."));
    connect(m_key, &QCheckBox::toggled, this, [this](bool b) { change(tr("Green screen"), false, false, [&](Clip &c, auto &) { c.key.on = b; }); });
    connect(m_keyColour, &QPushButton::clicked, this, [this] {
        const Clip *c = m_doc->project().findClip(m_video);
        if (!c) return;
        const QColor k = QColorDialog::getColor(QColor(QRgb(c->key.colour)), this, tr("Background colour"));
        if (k.isValid()) change(tr("Green screen"), false, true, [&](Clip &x, auto &) { x.key.colour = int(k.rgb() & 0xffffff); });
    });
    group(v, tr("Colour table (LUT)"), f);
    m_lut = new QPushButton(tr("Load a .cube file…")); m_lutClear = new QPushButton(tr("Remove"));
    auto *lr = new QHBoxLayout; lr->addWidget(m_lut, 1); lr->addWidget(m_lutClear);
    f->addRow(lr);
    slider(f, false, tr("Strength"), 0, 100, 100, 0, " %", G(lutMix));
#undef G
    connect(m_lut, &QPushButton::clicked, this, [this] {
        const QString s = QFileDialog::getOpenFileName(this, tr("Load a colour table"), QSettings().value("lutDir").toString(), "LUT (*.cube)");
        if (s.isEmpty()) return;
        QSettings().setValue("lutDir", QFileInfo(s).absolutePath());
        QString e;
        if (!loadLut(s, &e)) { QMessageBox::warning(this, tr("Colour table (LUT)"), e); return; }
        change(tr("Colour table (LUT)"), false, true, [&](Clip &c, auto &) { c.grade.lut = s; });
    });
    connect(m_lutClear, &QPushButton::clicked, this, [this] { change(tr("Colour table (LUT)"), false, true, [](Clip &c, auto &) { c.grade.lut.clear(); }); });
}

void Inspector::buildSound()
{
    auto *outer = page(tr("Sound"));
    m_soundContent = new QWidget;
    auto *v = new QVBoxLayout(m_soundContent);
    v->setContentsMargins(0, 0, 0, 0);
    outer->addWidget(m_soundContent);
    outer->addStretch();
    QFormLayout *f;
    group(v, tr("Level"), f);
    slider(f, true, tr("Volume"), -60, 12, 0, 1, " dB", [](const Clip &c) { return c.volume <= 0.001 ? -60.0 : 20 * std::log10(c.volume); }, [](Clip &c, double x) { c.volume = x <= -60 ? 0 : std::min(4.0, std::pow(10, x / 20)); }, "volume");
    slider(f, true, tr("Balance"), -100, 100, 0, 0, "", [](const Clip &c) { return c.sound.pan * 100; }, [](Clip &c, double x) { c.sound.pan = x / 100; }, "pan");
    auto *target = new QComboBox;
    target->addItem(tr("Web, YouTube (-14 LUFS)"), -14.0); target->addItem(tr("Podcast (-16 LUFS)"), -16.0); target->addItem(tr("Television (-23 LUFS)"), -23.0);
    target->setMinimumContentsLength(8); target->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    auto *norm = new QPushButton(tr("Match")); norm->setStyleSheet("padding:5px 8px;");
    norm->setToolTip(tr("Measures the loudness and brings it to the chosen level"));
    auto *nr = new QHBoxLayout; nr->addWidget(target, 1); nr->addWidget(norm);
    f->addRow(tr("Loudness"), nr);
    slider(f, true, tr("Gain"), -40, 40, 0, 1, " dB", [](const Clip &c) { return c.sound.gain; }, [](Clip &c, double x) { c.sound.gain = x; }, "gain");
    connect(norm, &QPushButton::clicked, this, [this, target] { if (!m_audios.isEmpty()) emit loudnessRequested(m_audios, target->currentData().toDouble()); });
    f->addRow(tr("Fade in"), spin(true, 0, 3600, 0.1, 2, " s", tr("Fade in"), [](auto &c, auto &p) { return p.toSeconds(c.fadeIn); }, [](Clip &c, auto &p, double x) { c.fadeIn = std::clamp<int64_t>(std::llround(x * p.fps.value()), 0, c.length - c.fadeOut); }));
    f->addRow(tr("Fade out"), spin(true, 0, 3600, 0.1, 2, " s", tr("Fade out"), [](auto &c, auto &p) { return p.toSeconds(c.fadeOut); }, [](Clip &c, auto &p, double x) { c.fadeOut = std::clamp<int64_t>(std::llround(x * p.fps.value()), 0, c.length - c.fadeIn); }));
    group(v, tr("Equaliser"), f);
    const QString bands[5] = {tr("Bass 80 Hz"), "250 Hz", "1 kHz", "4 kHz", tr("Treble 12 kHz")};
    static const char *bandIds[5] = {"eq0", "eq1", "eq2", "eq3", "eq4"};
    for (size_t i = 0; i < 5; ++i) slider(f, true, bands[i], -18, 18, 0, 1, " dB", [i](const Clip &c) { return c.sound.eq[i]; }, [i](Clip &c, double x) { c.sound.eq[i] = x; }, bandIds[i]);
    slider(f, true, tr("Low cut"), 0, 1000, 0, 0, " Hz", [](const Clip &c) { return c.sound.lowCut; }, [](Clip &c, double x) { c.sound.lowCut = x < 15 ? 0 : x; }, "lowCut");
    slider(f, true, tr("High cut"), 0, 20000, 0, 0, " Hz", [](const Clip &c) { return c.sound.highCut; }, [](Clip &c, double x) { c.sound.highCut = x < 200 ? 0 : x; }, "highCut");
    group(v, tr("Dynamics"), f);
    slider(f, true, tr("Noise gate"), -90, -10, -90, 0, " dB", [](const Clip &c) { return c.sound.gate; }, [](Clip &c, double x) { c.sound.gate = x; }, "gate");
    slider(f, true, tr("Compressor"), -60, 0, 0, 0, " dB", [](const Clip &c) { return c.sound.threshold; }, [](Clip &c, double x) { c.sound.threshold = x; }, "threshold");
    slider(f, true, tr("Ratio"), 1, 20, 3, 1, " : 1", [](const Clip &c) { return c.sound.ratio; }, [](Clip &c, double x) { c.sound.ratio = x; }, "ratio");
    slider(f, true, tr("Make-up gain"), 0, 24, 0, 1, " dB", [](const Clip &c) { return c.sound.makeup; }, [](Clip &c, double x) { c.sound.makeup = x; }, "makeup");
    group(v, tr("Space"), f);
    slider(f, true, tr("Reverb"), 0, 100, 0, 0, " %", [](const Clip &c) { return c.sound.reverb * 100; }, [](Clip &c, double x) { c.sound.reverb = x / 100; }, "reverb");
    auto *reset = new QPushButton(tr("Reset the sound"));
    v->addWidget(reset);
    connect(reset, &QPushButton::clicked, this, [this] { change(tr("Reset the sound"), true, true, [](Clip &c, auto &) { dropCurves(c, "Sound"); c.sound = {}; }); });
}

void Inspector::buildTracking()
{
    auto *outer = page(tr("Tracking"));
    m_trackContent = new QWidget;
    auto *v = new QVBoxLayout(m_trackContent);
    v->setContentsMargins(0, 0, 0, 0);
    outer->addWidget(m_trackContent);
    outer->addStretch();
    auto *help = new QLabel(tr("Follow a face, a car, a number plate… then hide it, attach a title or a 3D object to it, or keep it still."));
    help->setWordWrap(true); help->setStyleSheet(QString("color:%1;").arg(theme::dim.name()));
    auto *go = new QPushButton(tr("Follow an object…"));
    m_trackers = new QListWidget; m_trackers->setMaximumHeight(110);
    m_newShape = new QComboBox;
    m_newShape->addItem(theme::icon("rect"), tr("Rectangle")); m_newShape->addItem(theme::icon("ellipse"), tr("Ellipse")); m_newShape->addItem(theme::icon("lasso"), tr("Drawn by hand"));
    m_newShape->setToolTip(tr("Shape of the area to draw. Close to the object, the background disturbs the tracking less."));
    m_newShape->setCurrentIndex(std::clamp(QSettings().value("trackShape", 0).toInt(), 0, 2));
    connect(m_newShape, &QComboBox::activated, this, [](int i) { QSettings().setValue("trackShape", i); });
    auto *start = new QHBoxLayout; start->addWidget(m_newShape); start->addWidget(go, 1);
    v->addWidget(help); v->addLayout(start); v->addWidget(m_trackers);
    connect(go, &QPushButton::clicked, this, [this] { if (!m_video.isEmpty()) emit trackRequested(m_video, trackShape()); });
    connect(m_trackers, &QListWidget::currentRowChanged, this, [this] { if (!m_loading) load(); });
    connect(m_trackers, &QListWidget::itemChanged, this, [this](QListWidgetItem *i) { changeTracker(tr("Rename"), [&](Clip &, Tracker &t) { t.name = i->text(); }); });
    QFormLayout *f;
    m_trackerGroup = group(v, tr("Followed object"), f);
    m_hide = new QComboBox;
    m_hide->addItem(tr("Visible")); m_hide->addItem(tr("Pixelated")); m_hide->addItem(tr("Blurred")); m_hide->addItem(tr("Black"));
    m_amount = new ValueSlider(0, 100, 50, 0, " %"); m_grow = new ValueSlider(50, 250, 115, 0, " %");
    m_trackShape = new QComboBox; m_trackShape->addItem(tr("Rectangle")); m_trackShape->addItem(tr("Ellipse")); m_trackShape->addItem(tr("Drawn by hand…"));
    m_lock = new QCheckBox(tr("Keep this object still (stabilise)"));
    auto *title = new QPushButton(tr("Add a title that follows it")), *object = new QPushButton(tr("Add a 3D object that follows it")), *del = new QPushButton(tr("Delete the tracking"));
    f->addRow(tr("Object"), m_hide); f->addRow(tr("Strength"), m_amount); f->addRow(tr("Area"), m_grow);
    f->addRow(tr("Shape"), m_trackShape); f->addRow(m_lock); f->addRow(title); f->addRow(object); f->addRow(del);
    connect(m_hide, &QComboBox::activated, this, [this](int i) { changeTracker(tr("Hide the object"), [&](Clip &, Tracker &t) { t.hide = Hide(i); }); });
    connect(m_amount, &ValueSlider::changed, this, [this](double x) { changeTracker(tr("Strength"), [&](Clip &, Tracker &t) { t.amount = x / 100; }); });
    connect(m_grow, &ValueSlider::changed, this, [this](double x) { changeTracker(tr("Area"), [&](Clip &, Tracker &t) { t.grow = x / 100; }); });
    connect(m_trackShape, &QComboBox::activated, this, [this](int i) {
        const auto *t = currentTracker();
        if (i == 2) { load(); if (t) emit trackerShapeRequested(m_video, t->id); return; }
        changeTracker(tr("Area"), [&](Clip &, Tracker &t) { t.shape = MaskShape(i + 1); });
    });
    connect(object, &QPushButton::clicked, this, [this, object] {
        const auto *t = currentTracker();
        if (!t) return;
        QMenu menu;
        for (auto &m : m_doc->project().media) if (m.kind == MediaKind::Model) menu.addAction(theme::icon("cube"), m.name())->setData(m.id);
        if (!menu.isEmpty()) menu.addSeparator();
        auto *file = menu.addAction(tr("Choose a file…"));
        const QString id = t->id;
        auto *a = menu.actions().size() == 1 ? file : menu.exec(object->mapToGlobal(QPoint(0, object->height())));
        if (a) emit objectOnTrackerRequested(m_video, id, a->data().toString());
    });
    connect(m_lock, &QCheckBox::toggled, this, [this](bool b) { changeTracker(tr("Stabilise"), [&](Clip &c, Tracker &t) { c.lockId = b ? t.id : QString(); }); });
    connect(title, &QPushButton::clicked, this, [this] { if (auto *t = currentTracker()) emit titleOnTrackerRequested(m_video, t->id); });
    connect(del, &QPushButton::clicked, this, [this] {
        const auto *t = currentTracker();
        if (!t) return;
        const QString id = t->id;
        m_doc->apply(tr("Delete the tracking"), [&](Project &p) {
            for (auto &tr : p.tracks) for (auto &c : tr.clips) { std::erase_if(c.trackers, [&](auto &k) { return k.id == id; }); if (c.followId == id) c.followId.clear(); if (c.lockId == id) c.lockId.clear(); }
        });
    });
}

void Inspector::setRamp(const QString &preset)
{
    m_doc->apply(tr("Variable speed"), [&](Project &p) {
        for (auto &id : m_ids) {
            const Clip *c = p.findClip(id);
            if (!c || !edit::canRetime(p, *c) || (id != m_video && edit::withLinked(p, {id}).contains(m_video))) continue; // once for a picture and its sound
            const Retime r(*c);
            const Curve k = rampPreset(preset, r.source(double(c->in)), r.source(double(c->in + c->length)));
            edit::setRamp(p, {id}, k);
            if (!k.empty()) RampEditor::smoothen(p, {id});
        }
    });
    load();
}

void Inspector::playBackwards()
{
    if (!m_ids.isEmpty()) m_doc->apply(tr("Play backwards"), [&](Project &p) { edit::reverse(p, m_ids); });
    load();
}

void Inspector::setSpeed(double speed)
{
    if (m_ids.isEmpty()) return;
    m_doc->apply(tr("Speed"), [&](Project &p) {
        edit::setSpeed(p, m_ids, speed);
        // Slower than the file can follow: smooth by itself, unless chosen otherwise.
        for (auto &id : edit::withLinked(p, m_ids)) {
            Clip *c = p.findClip(id); const auto *m = c ? p.findMedia(c->mediaId) : nullptr;
            if (!m || m->kind != MediaKind::Video || c->speed != speed || m_doc->project().findClip(id)->speed < 1) continue;
            if (speed < 1 && c->fill == Fill::Repeat && FrameGen::available()) c->fill = Fill::Generate;
        }
    }, "speed" + m_ids.join(','));
}

MaskShape Inspector::trackShape() const { return MaskShape(m_newShape->currentIndex() + 1); }

const Tracker *Inspector::currentTracker() const
{
    const Clip *c = m_doc->project().findClip(m_video);
    const int r = m_trackers->currentRow();
    return c && r >= 0 && r < int(c->trackers.size()) ? &c->trackers[size_t(r)] : nullptr;
}

void Inspector::changeTracker(const QString &name, const std::function<void(Clip &, Tracker &)> &fn)
{
    const auto *t = currentTracker();
    if (m_loading || !t) return;
    const QString id = t->id; // both halves of a cut clip share the tracker
    m_doc->apply(name, [&](Project &p) { for (auto &tr : p.tracks) for (auto &c : tr.clips) for (auto &k : c.trackers) if (k.id == id) fn(c, k); }, name + id);
}

void Inspector::setSelection(const QStringList &ids) { m_ids = ids; load(); }
void Inspector::focusText() { setCurrentIndex(Picture); m_text->setFocus(); m_text->selectAll(); }
void Inspector::setPicture(const QImage &i) { m_scopes->setPicture(i); }

void Inspector::load()
{
    if (m_loading) return;
    m_loading = true;
    const auto &p = m_doc->project();
    m_videos.clear(); m_audios.clear();
    for (auto &id : m_ids) { int t = -1; if (p.findClip(id, &t)) (p.tracks[size_t(t)].video ? m_videos : m_audios) << id; }
    m_video = m_videos.value(0); m_audio = m_audios.value(0);
    int track = -1;
    const Clip *vc = m_video.isEmpty() ? nullptr : p.findClip(m_video, &track), *ac = m_audio.isEmpty() ? nullptr : p.findClip(m_audio), *any = vc ? vc : ac;
    // Animated settings show their value at the playhead.
    Clip live[2];
    for (int i = 0; i < 2; ++i) if (const Clip *&c = i ? ac : vc; c && !c->curves.empty()) { live[i] = clipAt(*c, double(std::clamp(m_frame, c->start, c->end() - 1))); live[i].curves = c->curves; if (any == c) any = &live[i]; c = &live[i]; }
    m_animated = (vc && !vc->curves.empty()) || (ac && !ac->curves.empty());
    for (auto *b : m_keys) {
        const Clip *c = b->audio ? ac : vc;
        const int64_t f = c ? std::clamp(m_frame, c->start, c->end() - 1) : 0;
        const bool on = c && c->curves.count(b->params.first());
        b->setState(!on ? KeyButton::Off : hasKey(*c, b->params.first(), f) ? KeyButton::Key : KeyButton::Animated);
        b->setEnabled(c);
    }
    const bool layer = vc && vc->kind == ClipKind::Adjust, dots = vc && vc->particles;
    m_particleGroup->setVisible(dots); m_fxGroup->setVisible(vc);
    if (dots) {
        m_particleKind->setCurrentIndex(std::max(0, m_particleKind->findData(vc->particles->preset)));
        m_particleWarm->setChecked(vc->particles->warm);
        for (int i = 0; i < 3; ++i) { QPixmap px(40, 14); px.fill(QColor(QRgb(vc->particles->colours[size_t(i)]))); m_particleColour[i]->setIcon(px); m_particleColour[i]->setIconSize(px.size()); }
    }
    const bool title = vc && vc->kind == ClipKind::Title;
    m_empty->setVisible(!any); m_name->setVisible(any);
    m_titleGroup->setVisible(title); m_lookGroup->setVisible(title); m_motionGroup->setVisible(title); m_shapeGroup->setVisible(vc && vc->shape);
    m_textPreset->setCurrentIndex(0);
    if (vc) {
        for (auto &l : m_loaders) l(*vc);
        for (auto &r : m_rows) r.form->setRowVisible(r.row, r.shown(*vc));
        m_blend->setCurrentIndex(std::max(0, m_blend->findData(int(vc->blend)))); m_matte->setCurrentIndex(int(vc->matte));
    }
    m_pictureGroup->setVisible(vc); m_fadeGroup->setVisible(vc); m_transitionGroup->setVisible(vc);
    const bool model = vc && vc->object;
    for (int r = 2; r <= 5; ++r) m_pictureForm->setRowVisible(r, !model); // an object is placed in its own page
    if (model != isTabVisible(Object)) { setTabVisible(Object, model); if (model) setCurrentIndex(Object); }
    m_object->setClip(model ? m_video : QString());
    if (auto *to = model ? m_objectPage : m_picturePage; to->indexOf(m_followGroup) < 0) to->insertWidget(model ? 0 : m_picturePage->indexOf(m_pictureGroup) + 1, m_followGroup);
    m_colourContent->setEnabled(vc); m_soundContent->setEnabled(ac);
    const auto *vm = vc ? p.findMedia(vc->mediaId) : nullptr;
    m_trackContent->setEnabled(vm && vm->kind == MediaKind::Video && vc->still < 0);
    if (any) {
        const auto *m = p.findMedia(any->mediaId);
        const QString n = title ? tr("Title") : layer ? tr("Effect layer: applies to everything below") : dots ? tr("Particles") : vc && vc->shape ? shapeName(vc->shape->kind) : m ? m->name() : tr("Missing media");
        m_name->setText(m_name->fontMetrics().elidedText(n, Qt::ElideMiddle, 240));
        m_name->setToolTip(m ? m->path + (m->width ? QString("\n%1 × %2 · %3 bit").arg(m->width).arg(m->height).arg(m->depth) : QString()) + (m->hasAudio ? "\n" + m->soundInfo() : QString()) : QString());
    }
    const bool runs = vm && (vm->kind == MediaKind::Video || vm->nest) && vc->still < 0;
    m_speedGroup->setVisible(runs);
    if (runs) {
        if (!m_speed->hasFocus() || std::abs(m_speed->value() - vc->speed * 100) > 0.05) m_speed->setValue(vc->speed * 100);
        m_fill->setCurrentIndex(int(vc->fill)); m_pitch->setChecked(vc->keepPitch); m_pitch->setVisible(vm->hasAudio && (vc->speed != 1 || !vc->ramp.empty()));
        const bool free = edit::canRetime(p, *vc);
        for (QWidget *k : {static_cast<QWidget *>(m_ramps), static_cast<QWidget *>(m_ramp), static_cast<QWidget *>(m_mirror)}) m_speedForm->setRowVisible(k, free);
        m_speedForm->setRowVisible(m_fill, !vm->nest);
        m_mirror->setChecked(vc->mirror >= 0); m_ramps->setCurrentIndex(vc->ramp.empty() ? 0 : m_ramps->count() - 1);
        m_ramp->setClip(vc->id);
        const double real = vm->fps.value() * vc->speed;
        const bool few = real < p.fps.value() * 0.995 && vc->ramp.empty() && !vm->nest;
        m_speedNote->setVisible(few);
        if (few) m_speedNote->setText(vc->fill == Fill::Generate ? tr("%1 filmed pictures per second, the others are generated up to %2.").arg(real, 0, 'g', 3).arg(p.fps.value(), 0, 'g', 4) : tr("Only %1 filmed pictures per second for a project at %2.").arg(real, 0, 'g', 3).arg(p.fps.value(), 0, 'g', 4));
    }
    for (auto &b : m_bound) if (const Clip *c = b.audio ? ac : vc) if (!b.w->hasFocus() || std::abs(b.w->value() - b.get(*c, p)) > 1e-3) b.w->setValue(b.get(*c, p));
    static const Clip blank;
    for (auto &b : m_sliders) b.w->setValue(b.get(b.audio ? (ac ? *ac : blank) : (vc ? *vc : blank)));
    m_key->setChecked(vc && vc->key.on);
    m_source->setEnabled(vm && vm->kind != MediaKind::Model && !vm->nest);
    m_source->setCurrentIndex(std::max(0, m_source->findData(vm ? vm->colour : QString("rec709"))));
    const Mask mask = vc ? vc->mask : Mask();
    m_maskShape->setCurrentIndex(int(mask.shape)); m_maskMode->setCurrentIndex(mask.colourOnly ? 0 : 1); m_maskInvert->setChecked(mask.invert); m_maskCurved->setChecked(mask.curved); m_maskCurved->setVisible(mask.shape == MaskShape::Free);
    m_maskFollow->clear(); m_maskFollow->addItem(tr("Nothing"), "");
    if (vc) for (auto &t : vc->trackers) m_maskFollow->addItem(t.name, t.id);
    m_maskFollow->setCurrentIndex(std::max(0, m_maskFollow->findData(mask.followId)));
    for (QWidget *w : {static_cast<QWidget *>(m_maskMode), static_cast<QWidget *>(m_maskFollow), static_cast<QWidget *>(m_maskInvert)}) w->setEnabled(mask.shape != MaskShape::None);
    { QPixmap px(40, 16); px.fill(QColor(QRgb(vc ? vc->key.colour : Key().colour))); m_keyColour->setIcon(px); m_keyColour->setIconSize(px.size()); }
    const Grade g = vc ? vc->grade : Grade();
    for (int i = 0; i < 3; ++i) {
        Rgb o; const double k[3] = {0.22, 0.45, 0.35}, lv[3] = {0.3, 0.9, 0.7};
        for (size_t c = 0; c < 3; ++c) o[c] = i == 0 ? g.lift[c] : std::log(std::max(1e-3, i == 1 ? g.gamma[c] : g.gain[c]));
        const double mean = (o[0] + o[1] + o[2]) / 3;
        for (auto &c : o) c /= k[i];
        double x, y; ColourWheel::fromOffset(o, x, y);
        m_wheels[i]->set(x, y, std::clamp(mean / lv[i], -1.0, 1.0));
    }
    m_lut->setText(g.lut.isEmpty() ? tr("Load a .cube file…") : QFileInfo(g.lut).completeBaseName()); m_lutClear->setEnabled(!g.lut.isEmpty());
    if (title) {
        if (m_text->toPlainText() != vc->text) m_text->setPlainText(vc->text);
        m_font->setCurrentFont(QFont(vc->font.isEmpty() ? "Sans Serif" : vc->font));
        m_bold->setChecked(vc->bold); m_shadow->setChecked(vc->shadow);
        QPixmap px(40, 16); px.fill(vc->color);
        m_color->setIcon(px); m_color->setIconSize(px.size());
    }
    if (vc) {
        m_transition->setCurrentIndex(std::max(0, m_transition->findData(vc->in_.type)));
        m_transitionLength->setValue(vc->in_.length > 0 ? p.toSeconds(vc->in_.length) : QSettings().value("transitionSeconds", 1.0).toDouble());
    }
    // Objects this clip could be attached to: those of the other clips.
    m_follow->clear(); m_follow->addItem(tr("Nothing"), "");
    QSet<QString> seen;
    for (auto &t : p.tracks) for (auto &c : t.clips) for (auto &k : c.trackers) if (c.id != m_video && !seen.contains(k.id)) { seen << k.id; m_follow->addItem(k.name, k.id); }
    m_followGroup->setVisible(vc && m_follow->count() > 1);
    if (vc) { m_follow->setCurrentIndex(std::max(0, m_follow->findData(vc->followId))); m_followScale->setChecked(vc->followScale); m_followRotation->setChecked(vc->followRotation); m_followScale->setEnabled(!vc->followId.isEmpty()); m_followRotation->setEnabled(!vc->followId.isEmpty()); }
    const int row = m_trackers->currentRow();
    m_trackers->clear();
    if (vc) for (auto &t : vc->trackers) { auto *i = new QListWidgetItem(t.name, m_trackers); i->setFlags(i->flags() | Qt::ItemIsEditable); }
    m_trackers->setVisible(m_trackers->count()); 
    if (m_trackers->count()) m_trackers->setCurrentRow(row < 0 || row >= m_trackers->count() ? m_trackers->count() - 1 : row);
    const auto *t = currentTracker();
    m_trackerGroup->setVisible(t);
    if (t) { m_hide->setCurrentIndex(int(t->hide)); m_amount->setValue(t->amount * 100); m_grow->setValue(t->grow * 100); m_trackShape->setCurrentIndex(int(t->shape) - 1); m_lock->setChecked(vc->lockId == t->id); }
    m_loading = false;
}

} // namespace omc
