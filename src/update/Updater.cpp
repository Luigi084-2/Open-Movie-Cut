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

// /Applications/Open-Movie-Cut.app, or nothing when the program does not run from such a folder.
static QString macApp()
{
    const QString dir = QCoreApplication::applicationDirPath();
    return dir.endsWith(".app/Contents/MacOS") ? dir.chopped(int(qstrlen("/Contents/MacOS"))) : QString();
}

Updater::Updater(QObject *parent)
    : QObject(parent), m_releases("https://api.github.com/repos/" OMC_REPO "/releases?per_page=10"), m_key(OMC_UPDATE_KEY), m_package(package()) {}

Updater::Package Updater::package()
{
#ifdef Q_OS_WIN
    return QFileInfo::exists(QCoreApplication::applicationDirPath() + "/unins000.exe") ? Package::Windows : Package::None;
#elif defined(Q_OS_MACOS)
    // Not from the disk image, nor from the hidden read-only copy that macOS
    // starts until the application is moved to its folder.
    const QString app = macApp();
    return !app.isEmpty() && !app.contains("/AppTranslocation/") && QFileInfo(app).isWritable() && QFileInfo(QFileInfo(app).path()).isWritable() ? Package::Mac : Package::None;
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

bool Updater::canInstall() const { return m_key.size() == 64 && m_package != Package::None; }

QString Updater::newNotes(const QString &text, const QVersionNumber &current)
{
    QStringList out;
    bool keep = true;
    for (const QString &l : text.split('\n')) {
        if (l.startsWith("## ")) {
            const auto v = QVersionNumber::fromString(l.mid(3).trimmed());
            keep = v.isNull() || v > current;
        }
        if (keep) out << l;
    }
    return out.join('\n').trimmed();
}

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
    const char *k = pkg == Package::Windows ? "windows" : pkg == Package::Deb ? "deb" : pkg == Package::Mac ? "mac" : "rpm";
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
    r.setTransferTimeout(30000); // without any data
    r.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    auto *rep = m_net.get(r);
    connect(rep, &QNetworkReply::finished, rep, &QObject::deleteLater);
    return rep;
}

void Updater::check(bool quiet)
{
    m_quiet = quiet;
    auto *r = get(m_releases);
    connect(r, &QNetworkReply::finished, this, [this, r] {
        if (r->error() != QNetworkReply::NoError) { if (!m_quiet) emit checkFailed(r->errorString()); return; }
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
    m_downloading = true; m_cancelled = false;
    fetchManifest();
}

void Updater::fetchManifest()
{
    auto stop = [this](const QString &m) { m_downloading = false; if (!m_cancelled) emit failed(m); };
    auto *j = get(m_assets["update.json"]);
    m_reply = j;
    connect(j, &QNetworkReply::finished, this, [this, j, stop] {
        if (j->error() != QNetworkReply::NoError) return stop(j->errorString());
        const QByteArray json = j->readAll();
        auto *s = get(m_assets["update.json.sig"]);
        m_reply = s;
        connect(s, &QNetworkReply::finished, this, [this, s, json, stop] {
            if (s->error() != QNetworkReply::NoError) return stop(s->errorString());
            if (!verify(json, s->readAll(), m_key) || !parseManifest(json, m_package, m_manifest)
                || m_manifest.version <= QVersionNumber::fromString(OMC_VERSION) || !m_assets.contains(m_manifest.file))
                return stop(tr("The update signature is not valid. Nothing was installed."));
            auto *d = get(m_assets[m_manifest.file]);
            m_reply = d;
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

void Updater::cancel()
{
    if (!m_downloading) return;
    m_cancelled = true;
    if (m_reply) m_reply->abort();
}

QStringList Updater::macInstall(const QString &image, const QString &app)
{
    // The running program keeps its files while its folder is renamed.
    static const char script[] = R"(
set -e
image=$1; app=$2
disk=$(mktemp -d)
trap 'hdiutil detach -quiet -force "$disk" 2>/dev/null || true; rmdir "$disk" 2>/dev/null || true; rm -rf "$app.new"' EXIT
hdiutil attach -quiet -nobrowse -readonly -noautoopen -mountpoint "$disk" "$image"
rm -rf "$app.new" "$app.old"
ditto "$disk/Open-Movie-Cut.app" "$app.new"
codesign --verify --deep --strict "$app.new"
mv "$app" "$app.old"
mv "$app.new" "$app" || { mv "$app.old" "$app"; exit 1; }
rm -rf "$app.old" || true
)";
    return {"/bin/sh", "-c", script, "sh", image, app};
}

void Updater::install()
{
#ifdef Q_OS_WIN
    // The installer closes what is still open, shows its progress, then starts the new version.
    if (QProcess::startDetached(m_file, {"/SILENT", "/SUPPRESSMSGBOXES", "/NORESTART", "/UPDATE=1"})) emit installed();
    else emit failed(tr("The update could not be installed.\n%1").arg(QDir::toNativeSeparators(m_file)));
#else
    QStringList cmd;
    const bool mac = m_package == Package::Mac;
    if (mac) cmd = macInstall(m_file, macApp());
    else if (m_package == Package::Deb) cmd = {"apt-get", "install", "-y", m_file};
    else if (QFileInfo::exists("/usr/bin/dnf")) cmd = {"dnf", "install", "-y", "--nogpgcheck", m_file}; // authenticity already checked above
    else if (QFileInfo::exists("/usr/bin/zypper")) cmd = {"zypper", "--non-interactive", "install", "--allow-unsigned-rpm", m_file};
    else cmd = {"rpm", "-U", m_file};
    auto *pr = new QProcess(this);
    connect(pr, &QProcess::errorOccurred, this, [this, pr](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart) return;
        emit failed(tr("The update could not be installed.\n%1").arg(pr->errorString()));
        pr->deleteLater();
    });
    connect(pr, &QProcess::finished, this, [this, pr, mac](int code, QProcess::ExitStatus st) {
        pr->deleteLater();
        if (code == 0 && st == QProcess::NormalExit) {
            // The new one starts once this one has closed.
            if (mac) QProcess::startDetached("/bin/sh", {"-c", "while kill -0 $1 2>/dev/null; do sleep 0.2; done; open \"$2\"", "sh", QString::number(QCoreApplication::applicationPid()), macApp()});
            else { QProcess::startDetached("/opt/open-movie-cut/bin/open-movie-cut", {}); }
            emit installed();
        } else emit failed(tr("The update could not be installed.\n%1").arg(QString::fromLocal8Bit(pr->readAllStandardError()).right(600)));
    });
    if (mac) pr->start(cmd.takeFirst(), cmd);
    else pr->start("pkexec", cmd); // the system asks for the password
#endif
}

} // namespace omc
