// SPDX-License-Identifier: GPL-3.0-or-later
// Self-update from GitHub releases. A release carries update.json (version and
// SHA-256 of each package) signed with Ed25519; nothing is ever run unless the
// signature matches the public key compiled into the program.
#pragma once
#include <QNetworkAccessManager>
#include <QObject>
#include <QUrl>
#include <QVersionNumber>

namespace omc {

struct Manifest {
    QVersionNumber version;
    QString file; QByteArray sha256; qint64 size = 0;
};

class Updater : public QObject {
    Q_OBJECT
public:
    explicit Updater(QObject *parent = nullptr);
    enum class Package { None, Windows, Deb, Rpm };
    static Package package();           // how this copy was installed
    static bool canInstall();           // key present and installed from a package
    static bool verify(const QByteArray &data, const QByteArray &signature, const QByteArray &publicKeyHex);
    static bool parseManifest(const QByteArray &json, Package, Manifest &out);
    void check(bool quiet);
    void download();
    bool install(QString *error);       // the application must quit afterwards
signals:
    void available(const QString &version, const QString &notes, const QUrl &page);
    void upToDate();
    void failed(const QString &message);
    void downloadProgress(qint64 done, qint64 total);
    void ready();
private:
    void fetchManifest();
    QNetworkReply *get(const QUrl &);
    QNetworkAccessManager m_net;
    QHash<QString, QUrl> m_assets;
    Manifest m_manifest;
    QString m_file;
    bool m_quiet = false, m_downloading = false;
};

} // namespace omc
