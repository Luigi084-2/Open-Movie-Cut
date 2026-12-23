// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QImage>
#include <QTabWidget>
#include <QTimer>
class QLineEdit;
class QListWidget;
class QListWidgetItem;

namespace omc {

constexpr const char *kEffectMime = "application/x-omc-effect"; // "transition:id", "look:id", "sound:id", "fx:id" or "particles:id"

// Ready-made transitions, colour styles and sound styles. Drag onto a clip or a
// cut, or double-click to apply to the selection. Previews move under the mouse.
class EffectsPanel : public QTabWidget {
    Q_OBJECT
public:
    explicit EffectsPanel(QWidget *parent = nullptr);
    void setPicture(const QImage &); // colour styles are shown on the current picture
signals:
    void applyRequested(const QString &effect);
private:
    QListWidget *makeList(const QString &title);
    void drawLooks();
    void animate();
    QListWidget *m_transitions, *m_looks, *m_sounds, *m_fx, *m_particles;
    QImage m_a, m_b, m_picture;
    QListWidgetItem *m_hover = nullptr, *m_dots = nullptr;
    double m_dotsTime = 0;
    QTimer m_dotsTimer, m_timer, m_redraw;
    double m_phase = 0;
};

} // namespace omc
