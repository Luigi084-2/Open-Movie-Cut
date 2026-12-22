// SPDX-License-Identifier: GPL-3.0-or-later
#include "Inspector.h"
#include "Theme.h"
#include "core/Edit.h"
#include <QCheckBox>
#include <QColorDialog>
#include <QDoubleSpinBox>
#include <QFontComboBox>
#include <QFormLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <cmath>

namespace omc {

static QWidget *group(const QString &title, QFormLayout *&form)
{
    auto *w = new QWidget;
    form = new QFormLayout(w);
    form->setContentsMargins(0, 6, 0, 10);
    form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    auto *l = new QLabel(title);
    l->setStyleSheet(QString("color:%1;font-weight:600;").arg(theme::accent.name()));
    form->addRow(l);
    return w;
}

QDoubleSpinBox *Inspector::spin(double lo, double hi, double step, int dec, const QString &suffix, const QString &name,
                                std::function<double(const Clip &, const Project &)> get, std::function<void(Clip &, const Project &, double)> set)
{
    auto *s = new QDoubleSpinBox;
    s->setRange(lo, hi); s->setSingleStep(step); s->setDecimals(dec); s->setSuffix(suffix);
    s->setKeyboardTracking(false);
    const bool a = m_buildingAudio;
    connect(s, &QDoubleSpinBox::valueChanged, this, [this, a, name, set](double v) {
        if (m_loading) return;
        const QString id = a ? m_audio : m_video;
        m_doc->apply(name, [&](Project &p) { if (auto *c = p.findClip(id)) set(*c, p, v); }, name + id);
    });
    m_bound.push_back({s, a, std::move(get)});
    return s;
}

Inspector::Inspector(Document *d, QWidget *parent) : QScrollArea(parent), m_doc(d)
{
    setWidgetResizable(true);
    setMinimumWidth(250);
    m_content = new QWidget;
    auto *v = new QVBoxLayout(m_content);
    v->setContentsMargins(14, 10, 14, 10);
    m_name = new QLabel;
    m_name->setStyleSheet("font-weight:600;");
    m_empty = new QLabel(tr("Select a clip in the timeline to change its settings."));
    m_empty->setWordWrap(true);
    m_empty->setStyleSheet(QString("color:%1;").arg(theme::dim.name()));
    v->addWidget(m_name);
    v->addWidget(m_empty);

    QFormLayout *f;
    m_titleGroup = group(tr("Text"), f);
    m_text = new QPlainTextEdit; m_text->setFixedHeight(76); m_text->setTabChangesFocus(true);
    m_font = new QFontComboBox; m_font->setMinimumWidth(80);
    m_color = new QPushButton;
    m_bold = new QCheckBox(tr("Bold")); m_shadow = new QCheckBox(tr("Shadow"));
    f->addRow(m_text);
    f->addRow(tr("Font"), m_font);
    f->addRow(tr("Size"), spin(1, 100, 0.5, 1, " %", tr("Text size"), [](auto &c, auto &) { return c.textSize * 100; }, [](Clip &c, auto &, double x) { c.textSize = x / 100; }));
    f->addRow(tr("Colour"), m_color);
    f->addRow(m_bold, m_shadow);
    auto change = [this](const QString &n, auto fn) { if (!m_loading) m_doc->apply(n, [&](Project &p) { if (auto *c = p.findClip(m_video)) fn(*c); }, n + m_video); };
    connect(m_text, &QPlainTextEdit::textChanged, this, [this, change] { change(tr("Edit text"), [&](Clip &c) { c.text = m_text->toPlainText(); }); });
    connect(m_font, &QFontComboBox::currentFontChanged, this, [change](const QFont &x) { change(tr("Font"), [&](Clip &c) { c.font = x.family(); }); });
    connect(m_bold, &QCheckBox::toggled, this, [change](bool b) { change(tr("Bold"), [&](Clip &c) { c.bold = b; }); });
    connect(m_shadow, &QCheckBox::toggled, this, [change](bool b) { change(tr("Shadow"), [&](Clip &c) { c.shadow = b; }); });
    connect(m_color, &QPushButton::clicked, this, [this, change] {
        const Clip *c = m_doc->project().findClip(m_video);
        if (!c) return;
        const QColor x = QColorDialog::getColor(c->color, this, tr("Text colour"), QColorDialog::ShowAlphaChannel);
        if (x.isValid()) change(tr("Colour"), [&](Clip &k) { k.color = x; });
    });

    m_pictureGroup = group(tr("Picture"), f);
    f->addRow(tr("Opacity"), spin(0, 100, 5, 0, " %", tr("Opacity"), [](auto &c, auto &) { return c.opacity * 100; }, [](Clip &c, auto &, double x) { c.opacity = x / 100; }));
    f->addRow(tr("Scale"), spin(1, 2000, 5, 1, " %", tr("Scale"), [](auto &c, auto &) { return c.scale * 100; }, [](Clip &c, auto &, double x) { c.scale = x / 100; }));
    f->addRow(tr("Position X"), spin(-20000, 20000, 10, 0, " px", tr("Position X"), [](auto &c, auto &p) { return c.x * p.width; }, [](Clip &c, auto &p, double x) { c.x = x / p.width; }));
    f->addRow(tr("Position Y"), spin(-20000, 20000, 10, 0, " px", tr("Position Y"), [](auto &c, auto &p) { return c.y * p.height; }, [](Clip &c, auto &p, double x) { c.y = x / p.height; }));
    f->addRow(tr("Rotation"), spin(-3600, 3600, 1, 1, " °", tr("Rotation"), [](auto &c, auto &) { return c.rotation; }, [](Clip &c, auto &, double x) { c.rotation = x; }));
    auto *reset = new QPushButton(tr("Reset picture"));
    f->addRow(reset);
    connect(reset, &QPushButton::clicked, this, [this] {
        m_doc->apply(tr("Reset picture"), [this](Project &p) { if (auto *c = p.findClip(m_video)) { c->x = c->y = c->rotation = 0; c->scale = c->opacity = 1; } });
    });

    m_fadeGroup = group(tr("Fades"), f);
    auto fades = [&](QFormLayout *form) {
        form->addRow(tr("Fade in"), spin(0, 3600, 0.1, 2, " s", tr("Fade in"), [](auto &c, auto &p) { return p.toSeconds(c.fadeIn); },
            [](Clip &c, auto &p, double x) { c.fadeIn = std::clamp<int64_t>(std::llround(x * p.fps.value()), 0, c.length - c.fadeOut); }));
        form->addRow(tr("Fade out"), spin(0, 3600, 0.1, 2, " s", tr("Fade out"), [](auto &c, auto &p) { return p.toSeconds(c.fadeOut); },
            [](Clip &c, auto &p, double x) { c.fadeOut = std::clamp<int64_t>(std::llround(x * p.fps.value()), 0, c.length - c.fadeIn); }));
    };
    fades(f);

    m_buildingAudio = true;
    m_audioGroup = group(tr("Sound"), f);
    f->addRow(tr("Volume"), spin(-60, 12, 1, 1, " dB", tr("Volume"), [](auto &c, auto &) { return c.volume <= 0.001 ? -60.0 : 20 * std::log10(c.volume); },
        [](Clip &c, auto &, double x) { c.volume = x <= -60 ? 0 : std::min(4.0, std::pow(10, x / 20)); }));
    fades(f);
    m_buildingAudio = false;

    for (auto *w : {m_titleGroup, m_pictureGroup, m_fadeGroup, m_audioGroup}) v->addWidget(w);
    v->addStretch();
    setWidget(m_content);
    connect(d, &Document::changed, this, &Inspector::load);
    load();
}

void Inspector::setSelection(const QStringList &ids) { m_ids = ids; load(); }
void Inspector::focusText() { m_text->setFocus(); m_text->selectAll(); }

void Inspector::load()
{
    m_loading = true;
    const auto &p = m_doc->project();
    m_video.clear(); m_audio.clear();
    for (auto &id : m_ids) {
        int t = -1;
        if (!p.findClip(id, &t)) continue;
        auto &slot = p.tracks[size_t(t)].video ? m_video : m_audio;
        if (slot.isEmpty()) slot = id;
    }
    const Clip *vc = p.findClip(m_video), *ac = p.findClip(m_audio), *any = vc ? vc : ac;
    const bool title = vc && vc->kind == ClipKind::Title;
    m_empty->setVisible(!any);
    m_name->setVisible(any);
    m_titleGroup->setVisible(title);
    m_pictureGroup->setVisible(vc); m_fadeGroup->setVisible(vc); m_audioGroup->setVisible(ac);
    if (any) {
        const auto *m = p.findMedia(any->mediaId);
        const QString n = title ? tr("Title") : m ? m->name() : tr("Missing media");
        m_name->setText(m_name->fontMetrics().elidedText(n, Qt::ElideMiddle, 240));
        m_name->setToolTip(m ? m->path + (m->hasAudio ? "\n" + m->soundInfo() : QString()) : QString());
    }
    for (auto &b : m_bound) if (const Clip *c = b.audio ? ac : vc) if (!b.w->hasFocus() || std::abs(b.w->value() - b.get(*c, p)) > 1e-3) b.w->setValue(b.get(*c, p));
    if (title) {
        if (m_text->toPlainText() != vc->text) m_text->setPlainText(vc->text);
        m_font->setCurrentFont(QFont(vc->font.isEmpty() ? "Sans Serif" : vc->font));
        m_bold->setChecked(vc->bold); m_shadow->setChecked(vc->shadow);
        QPixmap px(40, 16); px.fill(vc->color);
        m_color->setIcon(px); m_color->setIconSize(px.size());
    }
    m_loading = false;
}

} // namespace omc
