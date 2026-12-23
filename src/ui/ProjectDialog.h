// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Model.h"
#include <QDialog>
class QComboBox;
class QSpinBox;
namespace omc {
class ProjectDialog : public QDialog {
    Q_OBJECT
public:
    explicit ProjectDialog(const Project &, QWidget *parent = nullptr);
    QSize size() const;
    Rational fps() const;
    int sampleRate() const;
    bool hdr() const;
private:
    QComboBox *m_preset, *m_fps, *m_rate, *m_colour;
    QSpinBox *m_w, *m_h;
};
} // namespace omc
