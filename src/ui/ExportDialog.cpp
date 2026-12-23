// SPDX-License-Identifier: GPL-3.0-or-later
#include "ExportDialog.h"
#include "Theme.h"
#include "core/Subtitles.h"
#include "render/FrameGen.h"
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QFileDialog>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QSlider>
#include <QStandardItemModel>
#include <QThreadPool>
#include <QUrl>

namespace omc {

ExportDialog::ExportDialog(Snapshot p, const QString &path, QWidget *parent) : QDialog(parent), m_project(std::move(p))
{
    setWindowTitle(tr("Export the movie"));
    setMinimumWidth(540);
    m_form = new QWidget;
    auto *f = new QFormLayout(m_form);
    f->setContentsMargins(0, 0, 0, 0);
    m_path = new QLineEdit(path);
    auto *browse = new QPushButton("…");
    auto *pr = new QHBoxLayout; pr->addWidget(m_path, 1); pr->addWidget(browse);
    m_kind = new QComboBox;
    m_kind->addItem(tr("Picture and sound"), true);
    m_kind->addItem(tr("Sound only"), false);
    m_encoder = new QComboBox;
    m_encoder->addItem(tr("Looking for encoders…"));
    m_encoder->setEnabled(false);
    m_depth = new QComboBox;
    if (m_project->hdr) { m_depth->addItem(tr("HDR HLG, 10 bit"), "hlg"); m_depth->addItem(tr("HDR10 (PQ), 10 bit"), "pq"); }
    m_depth->addItem(tr("Standard, 8 bit"), "8"); m_depth->addItem(tr("Standard, 10 bit"), "10");
    m_depth->setToolTip(tr("10 bit: smoother skies and gradients. Not every old television can play it."));
    if (!m_project->hdr) m_depth->setCurrentIndex(std::max(0, m_depth->findData(QSettings().value("exportDepth", "8"))));
    m_alpha = new QCheckBox(tr("Keep what is empty transparent"));
    m_size = new QComboBox;
    m_size->addItem(tr("Project size (%1 × %2)").arg(m_project->width).arg(m_project->height), QSize(m_project->width, m_project->height));
    for (int h : {4320, 2160, 1440, 1080, 720, 480}) {
        const int w = int(double(m_project->width) * h / m_project->height + 0.5) & ~1;
        if (h != m_project->height && w <= kMaxSide) m_size->addItem(QString("%1 × %2").arg(w).arg(h), QSize(w, h));
    }
    m_fps = new QComboBox;
    const Rational own = m_project->fps;
    m_fps->addItem(tr("Project (%1 fps)").arg(own.value(), 0, 'g', 4), QPoint(0, 1));
    for (const Rational r : {Rational{24, 1}, {25, 1}, {30, 1}, {50, 1}, {60, 1}, {100, 1}, {120, 1}}) if (!(r == own)) m_fps->addItem(QString("%1 fps").arg(r.num), QPoint(r.num, r.den));
    m_fill = new QComboBox;
    if (FrameGen::available()) m_fill->addItem(tr("Generate them (smooth)"), int(Fill::Generate));
    m_fill->addItem(tr("Mix both neighbours"), int(Fill::Mix)); m_fill->addItem(tr("Repeat the previous one"), int(Fill::Repeat));
    m_fill->setToolTip(tr("From 30 to 60 or 120 fps, the pictures that were not filmed have to come from somewhere.\nGenerated: every movement is followed and drawn in between. Much faster with a graphics card."));
    m_quality = new QSlider(Qt::Horizontal);
    m_quality->setRange(12, 34); m_quality->setInvertedAppearance(true); m_quality->setInvertedControls(true);
    m_quality->setValue(QSettings().value("exportQuality", 20).toInt());
    m_qualityLabel = new QLabel;
    m_qualityLabel->setMinimumWidth(110);
    auto ql = [this] {
        const int v = m_quality->value();
        m_qualityLabel->setText(v <= 15 ? tr("Near lossless") : v <= 19 ? tr("Very high") : v <= 23 ? tr("High") : v <= 28 ? tr("Medium") : tr("Small file"));
    };
    ql();
    connect(m_quality, &QSlider::valueChanged, this, ql);
    auto *qr = new QHBoxLayout; qr->addWidget(m_quality, 1); qr->addWidget(m_qualityLabel);
    // Sound: compressed first and by default, lossless one click away.
    m_sound = new QComboBox;
    auto header = [this](const QString &t) {
        m_sound->addItem(t);
        auto *i = qobject_cast<QStandardItemModel *>(m_sound->model())->item(m_sound->count() - 1);
        i->setFlags(Qt::NoItemFlags);
        i->setForeground(theme::accent);
        QFont b = i->font(); b.setBold(true); i->setFont(b);
    };
    header(tr("Compressed"));
    m_sound->addItem(tr("AAC (recommended)"), "aac"); m_sound->addItem("MP3", "mp3"); m_sound->addItem("Opus", "opus");
    header(tr("Lossless"));
    m_sound->addItem("FLAC", "flac"); m_sound->addItem("ALAC (Apple)", "alac");
    m_sound->addItem(tr("WAV / PCM, uncompressed"), "pcm"); m_sound->addItem(tr("WAV / PCM 32 bit float"), "float");
    m_sound->setCurrentIndex(std::max(1, m_sound->findData(QSettings().value("soundCodec", "aac"))));
    m_kbps = new QComboBox;
    for (int k : {128, 192, 256, 320}) m_kbps->addItem(tr("%1 kbit/s").arg(k), k);
    m_kbps->setCurrentIndex(std::max(0, m_kbps->findData(QSettings().value("soundKbps", 256))));
    m_bits = new QComboBox;
    m_rate = new QComboBox;
    int best = 0;
    for (auto &t : m_project->tracks) if (!t.video) for (auto &c : t.clips) if (auto *m = m_project->findMedia(c.mediaId)) best = std::max(best, m->sampleRate);
    for (int hz : kSampleRates) m_rate->addItem(QString("%1 kHz").arg(hz / 1000.0) + (hz == best ? " · " + tr("source") : QString()), hz);
    m_rate->setCurrentIndex(m_rate->findData(m_project->sampleRate));
    auto *sr = new QHBoxLayout; sr->addWidget(m_sound, 1); sr->addWidget(m_kbps); sr->addWidget(m_bits); sr->addWidget(m_rate);
    f->addRow(tr("Content"), m_kind);
    f->addRow(tr("File"), pr);
    f->addRow(tr("Encoder"), m_encoder);
    f->addRow(tr("Picture"), m_depth);
    f->addRow(QString(), m_alpha);
    f->addRow(tr("Size"), m_size);
    f->addRow(tr("Frame rate"), m_fps);
    f->addRow(tr("Missing pictures"), m_fill);
    connect(m_fps, &QComboBox::currentIndexChanged, this, &ExportDialog::sync);
    f->addRow(tr("Quality"), qr);
    f->addRow(tr("Sound"), sr);
    m_subtitles = new QComboBox;
    m_subtitles->addItem(tr("In the picture"), false); m_subtitles->addItem(tr("In a separate .srt file (YouTube, players)"), true);
    m_subtitles->setCurrentIndex(QSettings().value("subtitleFile", false).toBool());
    f->addRow(tr("Subtitles"), m_subtitles);
    f->setRowVisible(m_subtitles, !subtitlesOf(*m_project).empty());
    m_videoRows = {m_encoder, m_depth, m_fps, m_fill, m_subtitles, m_size, m_quality, m_qualityLabel};
    connect(m_kind, &QComboBox::currentIndexChanged, this, &ExportDialog::sync);
    connect(m_sound, &QComboBox::currentIndexChanged, this, &ExportDialog::sync);
    connect(m_size, &QComboBox::currentIndexChanged, this, &ExportDialog::sync);
    connect(m_encoder, &QComboBox::activated, this, &ExportDialog::sync);
    connect(m_path, &QLineEdit::editingFinished, this, &ExportDialog::sync);

    m_bar = new QProgressBar; m_bar->setRange(0, 1000); m_bar->hide();
    m_status = new QLabel(tr("Length: %1").arg(timecode(m_project->duration(), m_project->fps)));
    m_status->setWordWrap(true);
    m_status->setStyleSheet(QString("color:%1;").arg(theme::dim.name()));
    m_start = new QPushButton(tr("Export")); m_start->setDefault(true); m_start->setEnabled(false);
    m_close = new QPushButton(tr("Close")); m_close->setAutoDefault(false);
    m_show = new QPushButton(tr("Open folder")); m_show->setAutoDefault(false); m_show->hide();
    auto *b = new QHBoxLayout; b->addWidget(m_show); b->addStretch(); b->addWidget(m_close); b->addWidget(m_start);
    auto *v = new QVBoxLayout(this);
    v->setSpacing(14); v->setContentsMargins(18, 18, 18, 18);
    v->addWidget(m_form); v->addWidget(m_bar); v->addWidget(m_status); v->addLayout(b);

    connect(browse, &QPushButton::clicked, this, [this] {
        const QString s = QFileDialog::getSaveFileName(this, tr("Export to"), m_path->text(),
            m_kind->currentData().toBool() ? "MP4 (*.mp4);;Matroska (*.mkv);;QuickTime (*.mov)" : "*." + QFileInfo(m_path->text()).suffix());
        if (!s.isEmpty()) { m_path->setText(s); sync(); }
    });
    connect(m_start, &QPushButton::clicked, this, &ExportDialog::begin);
    connect(m_close, &QPushButton::clicked, this, &ExportDialog::reject);
    connect(m_show, &QPushButton::clicked, this, [this] { QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(m_path->text()).absolutePath())); });
    connect(&m_exporter, &Exporter::progress, this, [this](qint64 d, qint64 t, double fps) {
        m_bar->setValue(int(d * 1000 / std::max<qint64>(1, t)));
        const int left = fps > 0 ? int(double(t - d) / fps) : 0;
        m_status->setText(tr("%1 fps — %2 remaining").arg(fps, 0, 'f', 1).arg(timecode(left, {1, 1}).left(8)));
    });
    connect(&m_exporter, &Exporter::finished, this, [this](bool ok, const QString &e) {
        setBusy(false);
        m_bar->setVisible(ok);
        m_show->setVisible(ok);
        if (ok) m_bar->setValue(1000);
        m_status->setText(ok ? tr("Export finished.") : e);
        m_status->setStyleSheet(QString("color:%1;").arg((ok ? theme::cyan : theme::pink).name()));
    });
    sync();
    // Probing GPU encoders can take a second: never on the GUI thread.
    QPointer<ExportDialog> self(this);
    QThreadPool::globalInstance()->start([self] {
        static const auto list = availableEncoders();
        QMetaObject::invokeMethod(qApp, [self] {
            if (!self) return;
            auto *c = self->m_encoder;
            c->clear();
            for (auto &e : list) { c->addItem(sequenceCodec(e.id) ? tr("Pictures: %1, 16 bit").arg(e.label) : e.gpu ? "⚡ " + e.label : e.label, e.id); c->setItemData(c->count() - 1, e.tenBits, Qt::UserRole + 1); }
            c->setCurrentIndex(std::max(0, c->findData(QSettings().value("encoder"))));
            c->setEnabled(true);
            self->m_probed = true;
            self->sync();
        });
    });
}

// Keeps the choices consistent: extension, sample depth, rate, picture size.
void ExportDialog::sync()
{
    const bool video = m_kind->currentData().toBool();
    for (auto *w : m_videoRows) w->setEnabled(video && (w != m_encoder || m_probed));
    m_start->setEnabled(m_probed || !video);
    const auto *c = SoundCodec::find(m_sound->currentData().toString());
    if (!c) return;
    const bool pictures = video && sequenceCodec(m_encoder->currentData().toString());
    const QString id = c->id;
    qobject_cast<QFormLayout *>(m_form->layout())->setRowVisible(m_alpha, pictures);
    qobject_cast<QFormLayout *>(m_form->layout())->setRowVisible(m_fill, video && m_fps->currentData().toPoint().x() > m_project->fps.value() * m_fps->currentData().toPoint().y());
    m_sound->setEnabled(!pictures);
    m_kbps->setVisible(!c->lossless);
    m_bits->setVisible(c->lossless && id != "float");
    const int was = m_bits->count() ? m_bits->currentData().toInt() : QSettings().value("soundBits", 24).toInt();
    m_bits->clear();
    for (int b : {16, 24, 32}) if (b < 32 || id != "alac") m_bits->addItem(tr("%1 bit").arg(b), b);
    m_bits->setCurrentIndex(std::max(m_bits->findData(std::min(was, id == "alac" ? 24 : 32)), 0));
    auto *model = qobject_cast<QStandardItemModel *>(m_rate->model());
    for (int i = 0; i < m_rate->count(); ++i) model->item(i)->setEnabled(c->rate(m_rate->itemData(i).toInt()) == m_rate->itemData(i).toInt());
    if (const int hz = m_rate->currentData().toInt(); c->rate(hz) != hz) m_rate->setCurrentIndex(m_rate->findData(c->rate(hz)));

    // What the encoder can write: 10 bits or not, HDR or not.
    const QString encoder = m_encoder->currentData().toString();
    const bool master = video && (encoder.startsWith("prores") || encoder.startsWith("dnxhr")), ten = m_encoder->currentData(Qt::UserRole + 1).toBool();
    if (m_probed && pictures) {
        m_depth->setEnabled(false); m_quality->setEnabled(false); m_qualityLabel->setEnabled(false); m_kbps->setEnabled(false); m_bits->setEnabled(false); m_rate->setEnabled(false);
        const QFileInfo f(m_path->text().trimmed());
        const QString want = sequenceSuffix(m_encoder->currentData().toString());
        if (!f.fileName().isEmpty() && f.suffix() != want) m_path->setText(f.path() + "/" + (f.suffix().size() > 4 ? f.fileName() : f.completeBaseName()) + "." + want);
        m_status->setText(tr("One numbered picture per frame, in the folder \"%1\", with the sound in a WAV file.").arg(QFileInfo(m_path->text()).completeBaseName()));
        return;
    }
    m_kbps->setEnabled(true); m_bits->setEnabled(true); m_rate->setEnabled(true);
    if (m_probed) {
        auto *dm = qobject_cast<QStandardItemModel *>(m_depth->model());
        for (int i = 0; i < m_depth->count(); ++i) dm->item(i)->setEnabled(m_depth->itemData(i).toString() == "8" ? !master : ten);
        if (!dm->item(m_depth->currentIndex())->isEnabled()) m_depth->setCurrentIndex(m_depth->findData(master ? "10" : "8"));
        m_quality->setEnabled(video && !master); m_qualityLabel->setEnabled(video && !master);
    }

    const QFileInfo fi(m_path->text().trimmed());
    const QString ext = fi.suffix().toLower();
    const bool videoExt = QStringList{"mp4", "mkv", "mov"}.contains(ext), wasPicture = QStringList{"png", "tif", "exr"}.contains(ext);
    if (!m_path->text().trimmed().isEmpty() && (videoExt != video || !c->fits(ext) || (master && ext == "mp4"))) {
        const QString next = master ? (c->fits("mov") ? "mov" : "mkv") : video ? (id == "pcm" || id == "float" ? "mkv" : "mp4") : id == "aac" || id == "alac" ? "m4a" : id == "pcm" || id == "float" ? "wav" : id;
        const bool known = videoExt || wasPicture || QStringList{"m4a", "mp3", "opus", "flac", "wav"}.contains(ext);
        m_path->setText(fi.path() + "/" + (known ? fi.completeBaseName() : fi.fileName()) + "." + next);
    }
    if (m_probed) { // graphics cards stop at 4096 pixels in H.264
        auto *em = qobject_cast<QStandardItemModel *>(m_encoder->model());
        const QSize sz = m_size->currentData().toSize();
        const bool huge = std::max(sz.width(), sz.height()) > 4096;
        for (int i = 0; i < m_encoder->count(); ++i) em->item(i)->setEnabled(!huge || !m_encoder->itemData(i).toString().startsWith("h264_"));
        if (m_encoder->count() && !em->item(m_encoder->currentIndex())->isEnabled())
            for (int i = 0; i < m_encoder->count(); ++i) if (em->item(i)->isEnabled() && !m_encoder->itemData(i).toString().startsWith("libx264")) { m_encoder->setCurrentIndex(i); break; }
    }
}

void ExportDialog::setBusy(bool on)
{
    m_form->setEnabled(!on);
    m_start->setEnabled(!on);
    m_close->setText(on ? tr("Cancel") : tr("Close"));
}

void ExportDialog::begin()
{
    sync();
    const QString path = m_path->text().trimmed();
    if (path.isEmpty()) return;
    if (QFileInfo::exists(path) && QMessageBox::question(this, windowTitle(), tr("%1 already exists. Replace it?").arg(QFileInfo(path).fileName())) != QMessageBox::Yes) return;
    ExportSettings s;
    s.path = path;
    s.encoder = m_encoder->currentData().toString();
    s.width = m_size->currentData().toSize().width(); s.height = m_size->currentData().toSize().height();
    s.fps = {m_fps->currentData().toPoint().x(), m_fps->currentData().toPoint().y()}; s.fill = Fill(m_fill->currentData().toInt());
    s.quality = m_quality->value();
    const QString depth = m_depth->currentData().toString();
    s.depth = depth == "8" ? 8 : 10;
    s.range = depth == "hlg" || depth == "pq" ? depth : "sdr";
    s.subtitleFile = m_subtitles->currentData().toBool();
    QSettings().setValue("subtitleFile", s.subtitleFile);
    if (!m_project->hdr) QSettings().setValue("exportDepth", depth);
    s.video = m_kind->currentData().toBool();
    s.audioCodec = m_sound->currentData().toString();
    s.audioKbps = m_kbps->currentData().toInt();
    s.audioBits = m_bits->currentData().toInt();
    s.audioRate = m_rate->currentData().toInt();
    QSettings().setValue("soundCodec", s.audioCodec);
    QSettings().setValue("soundKbps", s.audioKbps);
    QSettings().setValue("soundBits", s.audioBits);
    if (s.video) QSettings().setValue("encoder", s.encoder);
    QSettings().setValue("exportQuality", s.quality);
    QSettings().setValue("exportDir", QFileInfo(path).absolutePath());
    m_status->setStyleSheet(QString("color:%1;").arg(theme::dim.name()));
    s.alpha = m_alpha->isChecked();
    m_status->setText(tr("Preparing…"));
    m_show->hide();
    m_bar->setValue(0);
    m_bar->show();
    setBusy(true);
    m_exporter.start(m_project, s);
}

void ExportDialog::reject()
{
    if (m_exporter.running()) { m_exporter.cancel(); return; } // finished() re-enables the form
    QDialog::reject();
}

} // namespace omc
