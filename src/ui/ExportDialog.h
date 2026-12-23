// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "engine/Exporter.h"
#include <QDialog>
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QSlider;
namespace omc {
class ExportDialog : public QDialog {
    Q_OBJECT
public:
    ExportDialog(Snapshot, const QString &suggestedPath, QWidget *parent = nullptr);
    void reject() override;
private:
    void begin();
    void sync();
    void setBusy(bool);
    Snapshot m_project;
    Exporter m_exporter;
    QCheckBox *m_alpha;
    QLineEdit *m_path;
    QComboBox *m_kind, *m_encoder, *m_depth, *m_subtitles, *m_size, *m_sound, *m_kbps, *m_bits, *m_rate, *m_fps, *m_fill;
    QList<QWidget *> m_videoRows;
    bool m_probed = false;
    QSlider *m_quality;
    QLabel *m_qualityLabel, *m_status;
    QProgressBar *m_bar;
    QPushButton *m_start, *m_close, *m_show;
    QWidget *m_form;
};
} // namespace omc
