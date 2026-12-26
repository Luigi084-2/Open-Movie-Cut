// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Model.h"
#include <QCache>
#include <QHash>
#include <QImage>
#include <QObject>
#include <QSemaphore>
#include <QSet>
#include <QThreadPool>
#include <atomic>

namespace omc {

// Thumbnails and waveforms, computed in the background and kept in memory.
// GUI thread only; ask, get nothing the first time, repaint on updated().
class AssetCache : public QObject {
    Q_OBJECT
public:
    explicit AssetCache(QObject *parent = nullptr);
    ~AssetCache() override;
    void setProject(Snapshot p) { m_project = std::move(p); } // to draw the nested edits
    QImage thumbnail(const MediaItem &, double seconds);
    const std::vector<float> *peaks(const MediaItem &);
signals:
    void updated();
private:
    static constexpr int kHeight = 90;
    QCache<QString, QImage> m_thumbs;
    QHash<QString, std::vector<float>> m_peaks;
    QSet<QString> m_pending;
    QThreadPool m_pool;
    QSemaphore m_big{2};
    std::atomic<bool> m_quit{false};
    int m_priority = 0;
    QImage nestThumbnail(const MediaItem &, int second);
    Snapshot m_project;
    struct Drawer; std::shared_ptr<Drawer> m_drawer; // one at a time
};

} // namespace omc
