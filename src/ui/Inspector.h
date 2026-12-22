// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Document.h"
#include <QScrollArea>
class QCheckBox;
class QDoubleSpinBox;
class QFontComboBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;

namespace omc {

class Inspector : public QScrollArea {
    Q_OBJECT
public:
    explicit Inspector(Document *, QWidget *parent = nullptr);
    void setSelection(const QStringList &ids);
    void focusText();
private:
    void load();
    void edit(const QString &name, const std::function<void(Clip &, const Project &)> &);
    QDoubleSpinBox *spin(double lo, double hi, double step, int dec, const QString &suffix, const QString &name,
                         std::function<double(const Clip &, const Project &)> get, std::function<void(Clip &, const Project &, double)> set);
    Document *m_doc;
    QStringList m_ids;
    QString m_video, m_audio;       // clips edited by each group
    bool m_loading = false;
    QLabel *m_name, *m_empty;
    QWidget *m_titleGroup, *m_pictureGroup, *m_audioGroup, *m_fadeGroup, *m_content;
    QPlainTextEdit *m_text;
    QFontComboBox *m_font;
    QPushButton *m_color;
    QCheckBox *m_bold, *m_shadow;
    struct Bound { QDoubleSpinBox *w; bool audio; std::function<double(const Clip &, const Project &)> get; };
    std::vector<Bound> m_bound;
    bool m_buildingAudio = false;
};
} // namespace omc
