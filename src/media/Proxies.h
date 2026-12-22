// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Model.h"
#include <QHash>
#include <QSet>
#include <QObject>
#include <QThreadPool>
#include <atomic>
#include <functional>

namespace omc {

// Light copies of heavy videos (4K60, 8K, 120 fps...), made in the background
// and used by the preview only. Exports always read the original files.
class Proxies : public QObject {
    Q_OBJECT
public:
    static constexpr int kSide = 720; // height in landscape, width in portrait
    explicit Proxies(QObject *parent = nullptr);
    ~Proxies() override;
    static QString find(const QString &media); // empty when there is none; any thread
    static bool wanted(const MediaItem &);
    static QString folder();
    // Creates a proxy with the same timestamps as the source.
    static bool build(const QString &source, const QString &target, double duration, const std::function<bool(double)> &progress);

    void setEnabled(bool on);
    void update(const Project &);  // starts whatever is missing
    void clear();                  // deletes every proxy
    int percent(const QString &media) const { return m_progress.value(media, -1); }
signals:
    void progressed();
    void ready();
private:
    static QString fileFor(const QString &media);
    QHash<QString, int> m_progress; // media being processed
    QSet<QString> m_failed;
    QThreadPool m_pool;
    std::atomic<bool> m_quit{false};
    std::atomic<uint64_t> m_run{0};
    bool m_enabled = true;
};

} // namespace omc
