// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QImage>
#include <QTimer>
#include <QWidget>
#include <functional>
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QPushButton;
class QStackedWidget;

namespace omc {

// "transition:id", "look:id", "sound:id", "fx:id", "particles:id", "text:id" or "shape:id"
constexpr const char *kEffectMime = "application/x-omc-effect";

// Ready-made transitions, styles, texts, shapes. Drag onto a clip, a cut or an empty
// place, or double-click to apply to the selection. Previews move under the mouse.
class EffectsPanel : public QWidget {
    Q_OBJECT
public:
    enum Page { Transitions, Looks, Sounds, Effects, Particles, Texts, Shapes };
    explicit EffectsPanel(QWidget *parent = nullptr);
    void setPicture(const QImage &); // colour styles are shown on the current picture
    int currentIndex() const;
    void setCurrentIndex(int);
signals:
    void applyRequested(const QString &effect);
private:
    QListWidget *makeList(int page, const QString &title);
    void drawLooks();
    void animate();
    void moving(QListWidget *, double from, std::function<QPixmap(int, double)> tile); // shows its movement under the mouse
    QStackedWidget *m_pages;
    QPushButton *m_buttons[7];
    QListWidget *m_transitions, *m_looks, *m_sounds, *m_fx, *m_particles, *m_texts, *m_shapes;
    QImage m_a, m_b, m_picture;
    QListWidgetItem *m_hover = nullptr;
    QTimer m_timer, m_redraw;
    double m_phase = 0;
};

} // namespace omc
