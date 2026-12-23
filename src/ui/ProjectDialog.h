// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Model.h"
#include <QDialog>
#include <optional>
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
    std::optional<Fill> fill() const; // chosen for every clip, or nothing to change
private:
    QComboBox *m_preset, *m_fps, *m_rate, *m_colour, *m_fill;
    QSpinBox *m_w, *m_h;
};
} // namespace omc
