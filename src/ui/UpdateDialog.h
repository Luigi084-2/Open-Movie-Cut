// SPDX-License-Identifier: GPL-3.0-or-later
// One window for the whole update: what is new, download, install, restart.
#pragma once
#include <QDialog>
#include <QUrl>
#include <functional>
class QCheckBox;
class QLabel;
class QProgressBar;
class QPushButton;

namespace omc {
class Updater;

class UpdateDialog : public QDialog {
    Q_OBJECT
public:
    // beforeQuit: offers to save the project; false = the user changed his mind.
    UpdateDialog(Updater &, const QString &version, const QString &notes, const QUrl &page, std::function<bool()> beforeQuit, QWidget *parent = nullptr);
    void reject() override;
signals:
    void restarting(); // the new version is being installed: the program must leave
private:
    enum class State { Offer, Download, Ready, Install };
    void go();
    void setState(State);
    Updater &m_updater;
    QString m_version;
    QUrl m_page;
    std::function<bool()> m_beforeQuit;
    State m_state = State::Offer;
    bool m_direct;
    QLabel *m_text;
    QProgressBar *m_bar;
    QCheckBox *m_skip;
    QPushButton *m_go, *m_later;
};
} // namespace omc
