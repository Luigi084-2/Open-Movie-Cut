// SPDX-License-Identifier: GPL-3.0-or-later
#include "UpdateDialog.h"
#include "update/Updater.h"
#include <QCheckBox>
#include <QDesktopServices>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QTextBrowser>
#include <QVBoxLayout>

namespace omc {

UpdateDialog::UpdateDialog(Updater &u, const QString &version, const QString &notes, const QUrl &page, std::function<bool()> beforeQuit, QWidget *parent)
    : QDialog(parent), m_updater(u), m_version(version), m_page(page), m_beforeQuit(std::move(beforeQuit)), m_direct(u.canInstall())
{
    setWindowTitle(tr("Update available"));
    setMinimumWidth(560);
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(20, 18, 20, 16); v->setSpacing(12);
    auto *title = new QLabel(QString("<span style='font-size:17px;font-weight:600'>%1</span><br>%2")
        .arg(tr("Open-Movie-Cut %1 is available").arg(version), tr("You have version %1.").arg(OMC_VERSION)));
    v->addWidget(title);
    auto *n = new QTextBrowser;
    n->setOpenExternalLinks(true);
    n->setMarkdown(Updater::newNotes(notes, QVersionNumber::fromString(OMC_VERSION)));
    n->setMinimumHeight(230);
    v->addWidget(n, 1);
    m_text = new QLabel; m_text->setWordWrap(true);
    v->addWidget(m_text);
    m_bar = new QProgressBar; m_bar->setRange(0, 1000); m_bar->setTextVisible(false); m_bar->setFixedHeight(8);
    v->addWidget(m_bar);
    auto *h = new QHBoxLayout;
    m_skip = new QCheckBox(tr("Skip this version"));
    m_skip->setChecked(QSettings().value("skippedUpdate").toString() == version);
    m_later = new QPushButton; m_go = new QPushButton; m_go->setDefault(true); m_go->setObjectName("primary");
    h->addWidget(m_skip); h->addStretch(); h->addWidget(m_later); h->addWidget(m_go);
    v->addLayout(h);
    connect(m_go, &QPushButton::clicked, this, &UpdateDialog::go);
    connect(m_later, &QPushButton::clicked, this, &UpdateDialog::reject);
    connect(m_skip, &QCheckBox::toggled, this, [this](bool on) {
        if (on) QSettings().setValue("skippedUpdate", m_version); else QSettings().remove("skippedUpdate");
        setState(m_state);
    });
    connect(&u, &Updater::downloadProgress, this, [this](qint64 d, qint64 t) {
        if (t <= 0) return;
        m_bar->setValue(int(d * 1000 / t));
        m_text->setText(tr("Downloading… %1 of %2 MB").arg(d / 1000000).arg(t / 1000000));
    });
    connect(&u, &Updater::failed, this, [this](const QString &e) {
        setState(m_state == State::Install ? State::Ready : State::Offer);
        QMessageBox::warning(this, tr("Update"), e);
    });
    connect(&u, &Updater::ready, this, [this] { setState(State::Ready); go(); }); // straight on: one click is enough
    connect(&u, &Updater::installed, this, [this] { emit restarting(); accept(); });
    setState(State::Offer);
}

void UpdateDialog::setState(State s)
{
    m_state = s;
    m_bar->setVisible(s == State::Download || s == State::Install);
    m_bar->setRange(0, s == State::Install ? 0 : 1000);
    m_skip->setVisible(s == State::Offer);
    m_go->setVisible(s == State::Offer || s == State::Ready);
    m_go->setEnabled(!m_skip->isChecked());
    m_go->setText(m_direct ? tr("Install") : tr("Open the download page"));
    m_later->setVisible(s != State::Install);
    m_later->setText(s == State::Download ? tr("Cancel") : m_skip->isChecked() ? tr("Close") : tr("Later"));
#ifdef Q_OS_MACOS
    const QString alone = tr("Put Open-Movie-Cut in the Applications folder and start it from there: it will then update itself.");
#else
    const QString alone = tr("This copy was not installed with the installer: it cannot update itself.");
#endif
    if (s == State::Offer) m_text->setText(m_direct ? tr("Open-Movie-Cut closes, updates itself and starts again on your project. You can save it first.")
                                                    : alone);
    else if (s == State::Download) { m_bar->setValue(0); m_text->setText(tr("Downloading…")); }
    else if (s == State::Ready) m_text->setText(tr("The update is ready."));
    else m_text->setText(tr("Installing…"));
}

void UpdateDialog::go()
{
    if (!m_direct) { QDesktopServices::openUrl(m_page); accept(); return; }
    if (m_state == State::Offer) { setState(State::Download); m_updater.download(); return; }
    if (m_beforeQuit && !m_beforeQuit()) return; // stays ready
    setState(State::Install);
    m_updater.install();
}

void UpdateDialog::reject()
{
    if (m_state == State::Install) return;
    if (m_state == State::Download) { m_updater.cancel(); setState(State::Offer); return; }
    QDialog::reject();
}

} // namespace omc
