// SPDX-License-Identifier: GPL-3.0-or-later
#include "ProjectDialog.h"
#include "render/FrameGen.h"
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QSpinBox>

namespace omc {

static const Rational kRates[] = {{24000, 1001}, {24, 1}, {25, 1}, {30000, 1001}, {30, 1}, {50, 1}, {60000, 1001}, {60, 1}, {100, 1}, {120000, 1001}, {120, 1}};

ProjectDialog::ProjectDialog(const Project &p, QWidget *parent) : QDialog(parent)
{
    setWindowTitle(tr("Project settings"));
    auto *f = new QFormLayout(this);
    m_preset = new QComboBox;
    m_preset->addItem(tr("Custom"), QSize());
    m_preset->addItem("Full HD 1920 × 1080", QSize(1920, 1080));
    m_preset->addItem("4K UHD 3840 × 2160", QSize(3840, 2160));
    m_preset->addItem("8K UHD 7680 × 4320", QSize(7680, 4320));
    m_preset->addItem("8K DCI 8192 × 4320", QSize(8192, 4320));
    m_preset->addItem("4K DCI 4096 × 2160", QSize(4096, 2160));
    m_preset->addItem("QHD 2560 × 1440", QSize(2560, 1440));
    m_preset->addItem("HD 1280 × 720", QSize(1280, 720));
    m_preset->addItem(tr("Vertical 1080 × 1920 (Shorts, Reels, TikTok)"), QSize(1080, 1920));
    m_preset->addItem(tr("Square 1080 × 1080"), QSize(1080, 1080));
    m_preset->addItem("Ultrawide 5120 × 1440", QSize(5120, 1440));
    m_w = new QSpinBox; m_h = new QSpinBox;
    for (auto *s : {m_w, m_h}) { s->setRange(16, kMaxSide); s->setSingleStep(2); }
    m_w->setValue(p.width); m_h->setValue(p.height);
    m_fps = new QComboBox;
    int cur = -1;
    for (auto &r : kRates) {
        if (r == p.fps) cur = m_fps->count();
        m_fps->addItem(QString::number(r.value(), 'g', 5) + " fps", QPoint(r.num, r.den));
    }
    if (cur < 0) { cur = m_fps->count(); m_fps->addItem(QString::number(p.fps.value(), 'g', 5) + " fps", QPoint(p.fps.num, p.fps.den)); }
    m_fps->setCurrentIndex(cur);
    f->addRow(tr("Format"), m_preset);
    f->addRow(tr("Width"), m_w); f->addRow(tr("Height"), m_h);
    m_rate = new QComboBox;
    for (int r : kSampleRates) m_rate->addItem(QString("%1 kHz").arg(r / 1000.0), r);
    m_rate->setCurrentIndex(m_rate->findData(p.sampleRate));
    m_rate->setToolTip(tr("Playback rate. Each export can use its own."));
    f->addRow(tr("Frame rate"), m_fps);
    m_fill = new QComboBox;
    m_fill->addItem(tr("Leave the clips as they are"), -1); m_fill->addItem(tr("Repeat the previous one"), 0); m_fill->addItem(tr("Mix both neighbours"), 1);
    if (FrameGen::available()) m_fill->addItem(tr("Generate them (smooth)"), 2);
    m_fill->setToolTip(tr("For the videos that have fewer pictures per second than the project: 30 fps files in a 60 fps project, for example."));
    f->addRow(tr("Missing pictures"), m_fill);
    m_colour = new QComboBox;
    m_colour->addItem(tr("Standard (Rec.709)"), false); m_colour->addItem(tr("HDR (Rec.2020)"), true);
    m_colour->setCurrentIndex(p.hdr);
    m_colour->setToolTip(tr("HDR keeps brighter highlights and richer colours for HDR televisions, phones and YouTube.\nEvery file is converted by itself, and the movie can still be exported in standard colours."));
    f->addRow(tr("Colours"), m_colour);
    f->addRow(tr("Sound"), m_rate);
    auto sync = [this] { const int i = m_preset->findData(QSize(m_w->value(), m_h->value())); m_preset->setCurrentIndex(std::max(0, i)); };
    sync();
    connect(m_preset, &QComboBox::activated, this, [this] {
        const QSize s = m_preset->currentData().toSize();
        if (s.isValid() && !s.isEmpty()) { m_w->setValue(s.width()); m_h->setValue(s.height()); }
    });
    connect(m_w, &QSpinBox::valueChanged, this, sync); connect(m_h, &QSpinBox::valueChanged, this, sync);
    auto *b = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(b, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(b, &QDialogButtonBox::rejected, this, &QDialog::reject);
    f->addRow(b);
}

QSize ProjectDialog::size() const { return {m_w->value(), m_h->value()}; }
std::optional<Fill> ProjectDialog::fill() const { const int i = m_fill->currentData().toInt(); return i < 0 ? std::nullopt : std::optional(Fill(i)); }
int ProjectDialog::sampleRate() const { return m_rate->currentData().toInt(); }
bool ProjectDialog::hdr() const { return m_colour->currentData().toBool(); }
Rational ProjectDialog::fps() const { const auto p = m_fps->currentData().toPoint(); return {p.x(), p.y()}; }

} // namespace omc
