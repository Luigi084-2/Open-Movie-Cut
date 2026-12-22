// SPDX-License-Identifier: GPL-3.0-or-later
#include "Updater.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QProcess>
#include <QStandardPaths>
extern "C" {
#include "monocypher-ed25519.h"
}

namespace omc {

Updater::Updater(QObject *parent) : QObject(parent) {}

Updater::Package Updater::package()
{
#ifdef Q_OS_WIN
    return QFileInfo::exists(QCoreApplication::applicationDirPath() + "/unins000.exe") ? Package::Windows : Package::None;
#else
    static const Package p = [] {
        const QString exe = QCoreApplication::applicationFilePath();
        if (!exe.startsWith("/opt/open-movie-cut/")) return Package::None;
        auto owns = [&](const char *tool, const char *arg) { return QProcess::execute(tool, {arg, exe}) == 0; };
        if (QFileInfo::exists("/usr/bin/dpkg") && owns("dpkg", "-S")) return Package::Deb;
        if (QFileInfo::exists("/usr/bin/rpm") && owns("rpm", "-qf")) return Package::Rpm;
        return Package::None;
    }();
    return p;
#endif
}

bool Updater::canInstall() { return sizeof(OMC_UPDATE_KEY) == 65 && package() != Package::None; }

bool Updater::verify(const QByteArray &data, const QByteArray &sig, const QByteArray &keyHex)
{
    const QByteArray key = QByteArray::fromHex(keyHex);
    if (sig.size() != 64 || key.size() != 32) return false;
    auto u = [](const QByteArray &b) { return reinterpret_cast<const uint8_t *>(b.constData()); };
    return crypto_ed25519_check(u(sig), u(key), u(data), size_t(data.size())) == 0;
}

bool Updater::parseManifest(const QByteArray &json, Package pkg, Manifest &out)
{
    const auto o = QJsonDocument::fromJson(json).object();
    out.version = QVersionNumber::fromString(o["version"].toString());
    const char *k = pkg == Package::Windows ? "windows" : pkg == Package::Deb ? "deb" : "rpm";
    const auto f = o["files"].toObject()[k].toObject();
    out.file = f["name"].toString();
    out.sha256 = QByteArray::fromHex(f["sha256"].toString().toLatin1());
    out.size = qint64(f["size"].toDouble());
    return !out.version.isNull() && !out.file.isEmpty() && !out.file.contains('/') && !out.file.contains('\\') && out.sha256.size() == 32 && out.size > 0;
}

QNetworkReply *Updater::get(const QUrl &u)
{
    QNetworkRequest r(u);
    r.setRawHeader("User-Agent", "Open-Movie-Cut/" OMC_VERSION);
    r.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    auto *rep = m_net.get(r);
    connect(rep, &QNetworkReply::finished, rep, &QObject::deleteLater);
    return rep;
}

void Updater::check(bool quiet)
{
    m_quiet = quiet;
    auto *r = get(QUrl("https://api.github.com/repos/" OMC_REPO "/releases?per_page=10"));
    connect(r, &QNetworkReply::finished, this, [this, r] {
        if (r->error() != QNetworkReply::NoError) { if (!m_quiet) emit failed(r->errorString()); return; }
        QVersionNumber best = QVersionNumber::fromString(OMC_VERSION);
        QJsonObject pick;
        for (auto v : QJsonDocument::fromJson(r->readAll()).array()) {
            const auto o = v.toObject();
            QString tag = o["tag_name"].toString();
            if (tag.startsWith('v')) tag.remove(0, 1);
            const auto ver = QVersionNumber::fromString(tag);
            if (!o["draft"].toBool() && ver > best) { best = ver; pick = o; }
        }
        if (pick.isEmpty()) { if (!m_quiet) emit upToDate(); return; }
        m_assets.clear();
        for (auto a : pick["assets"].toArray())
            m_assets[a.toObject()["name"].toString()] = QUrl(a.toObject()["browser_download_url"].toString());
        emit available(best.toString(), pick["body"].toString(), QUrl(pick["html_url"].toString()));
    });
}

void Updater::download()
{
    if (m_downloading) return;
    if (!canInstall() || !m_assets.contains("update.json") || !m_assets.contains("update.json.sig")) {
        emit failed(tr("This release cannot be installed automatically. Please download it from the website."));
        return;
    }
    m_downloading = true;
    fetchManifest();
}

void Updater::fetchManifest()
{
    auto stop = [this](const QString &m) { m_downloading = false; emit failed(m); };
    auto *j = get(m_assets["update.json"]);
    connect(j, &QNetworkReply::finished, this, [this, j, stop] {
        if (j->error() != QNetworkReply::NoError) return stop(j->errorString());
        const QByteArray json = j->readAll();
        auto *s = get(m_assets["update.json.sig"]);
        connect(s, &QNetworkReply::finished, this, [this, s, json, stop] {
            if (s->error() != QNetworkReply::NoError) return stop(s->errorString());
            if (!verify(json, s->readAll(), OMC_UPDATE_KEY) || !parseManifest(json, package(), m_manifest)
                || m_manifest.version <= QVersionNumber::fromString(OMC_VERSION) || !m_assets.contains(m_manifest.file))
                return stop(tr("The update signature is not valid. Nothing was installed."));
            auto *d = get(m_assets[m_manifest.file]);
            connect(d, &QNetworkReply::downloadProgress, this, [this, d](qint64 a, qint64) {
                if (a > m_manifest.size) d->abort();
                emit downloadProgress(a, m_manifest.size);
            });
            connect(d, &QNetworkReply::finished, this, [this, d, stop] {
                if (d->error() != QNetworkReply::NoError) return stop(d->errorString());
                const QByteArray data = d->readAll();
                if (data.size() != m_manifest.size || QCryptographicHash::hash(data, QCryptographicHash::Sha256) != m_manifest.sha256)
                    return stop(tr("The downloaded file is damaged. Nothing was installed."));
                const QString dir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/update";
                QDir(dir).removeRecursively();
                QDir().mkpath(dir);
                QFile f(m_file = dir + "/" + m_manifest.file);
                if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size()) return stop(f.errorString());
                f.close();
                m_downloading = false;
                emit ready();
            });
        });
    });
}

bool Updater::install(QString *error)
{
    const auto p = package();
    if (p == Package::Windows) // the installer waits for us, updates, then starts the new version
        return QProcess::startDetached(m_file, {"/SILENT", "/SUPPRESSMSGBOXES", "/NORESTART", "/UPDATE=1"});
    QStringList cmd;
    if (p == Package::Deb) cmd = {"apt-get", "install", "-y", m_file};
    else if (QFileInfo::exists("/usr/bin/dnf")) cmd = {"dnf", "install", "-y", "--nogpgcheck", m_file}; // authenticity already checked above
    else if (QFileInfo::exists("/usr/bin/zypper")) cmd = {"zypper", "--non-interactive", "install", "--allow-unsigned-rpm", m_file};
    else cmd = {"rpm", "-U", m_file};
    QProcess pr;
    pr.start("pkexec", cmd);
    if (!pr.waitForStarted() || !pr.waitForFinished(600000) || pr.exitCode() != 0) {
        if (error) *error = QString::fromLocal8Bit(pr.readAllStandardError()).right(600);
        return false;
    }
    QProcess::startDetached(QCoreApplication::applicationFilePath(), {});
    return true;
}

} // namespace omc
