// SPDX-License-Identifier: GPL-3.0-or-later
// Self-update from GitHub releases. A release carries update.json (version and
// SHA-256 of each package) signed with Ed25519; nothing is ever run unless the
// signature matches the public key compiled into the program.
#pragma once
#include <QNetworkAccessManager>
#include <QObject>
#include <QPointer>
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
    enum class Package { None, Windows, Deb, Rpm, Mac };
    static Package package();           // how this copy was installed
    bool canInstall() const;            // key present and installed from a package
    // The part of the notes about versions newer than this one.
    static QString newNotes(const QString &changelog, const QVersionNumber &current);
    // For the tests: another server, key and kind of package.
    void setSource(const QUrl &releases, const QByteArray &key, Package p) { m_releases = releases; m_key = key; m_package = p; }
    // Replaces an application folder of macOS by the one of a disk image. All or nothing.
    static QStringList macInstall(const QString &image, const QString &app);
    QString file() const { return m_file; }
    static bool verify(const QByteArray &data, const QByteArray &signature, const QByteArray &publicKeyHex);
    static bool parseManifest(const QByteArray &json, Package, Manifest &out);
    void check(bool quiet);
    void download();
    void cancel();                      // stops the download
    void install();                     // then installed(): the application must quit, the new one starts by itself
signals:
    void available(const QString &version, const QString &notes, const QUrl &page);
    void upToDate();
    void checkFailed(const QString &message);
    void failed(const QString &message);
    void downloadProgress(qint64 done, qint64 total);
    void ready();
    void installed();
private:
    void fetchManifest();
    QNetworkReply *get(const QUrl &);
    QNetworkAccessManager m_net;
    QUrl m_releases;
    QByteArray m_key;
    Package m_package;
    QPointer<QNetworkReply> m_reply;
    QHash<QString, QUrl> m_assets;
    Manifest m_manifest;
    QString m_file;
    bool m_quiet = false, m_downloading = false, m_cancelled = false;
};

} // namespace omc
