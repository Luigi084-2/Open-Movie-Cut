// SPDX-License-Identifier: GPL-3.0-or-later
#include "AssetCache.h"
#include "Media.h"
#include "render/Renderer3D.h"
#include "Proxies.h"
#include "render/ColourSpace.h"
#include <cmath>
#include <thread>

namespace omc {

AssetCache::AssetCache(QObject *parent) : QObject(parent), m_thumbs(6000)
{
    // Leave cores to playback, which matters more than thumbnails.
    m_pool.setMaxThreadCount(std::max(1, int(std::thread::hardware_concurrency()) / 2));
    m_pool.setThreadPriority(QThread::LowPriority);
}

AssetCache::~AssetCache() { m_quit = true; m_pool.clear(); m_pool.waitForDone(); }

QImage AssetCache::thumbnail(const MediaItem &m, double t)
{
    const int sec = m.kind == MediaKind::Image || m.kind == MediaKind::Model ? 0 : std::max(0, int(t));
    const QString key = m.path + '|' + m.colour + '|' + QString::number(sec);
    if (auto *i = m_thumbs.object(key)) return *i;
    if (!m_pending.contains(key)) {
        m_pending.insert(key);
        // Latest request first: what is on screen now comes before old zoom levels.
        m_pool.start([this, key, path = m.path, still = m.kind == MediaKind::Image, model = m.kind == MediaKind::Model, big = m.width * m.height > 9000000, colour = m.colour, at = m.fileTime(sec)] {
            if (m_quit) return;
            QImage im;
            if (model) im = modelPicture(path, {kHeight * 32 / 9, kHeight * 2});
            else if (still) im = loadStill(path, kHeight * 2);
            else {
                const QString proxy = Proxies::find(path);
                // An 8K decoder can take 1 GB: only a couple of them at once.
                if (big && proxy.isEmpty()) m_big.acquire();
                im = VideoDecoder(proxy.isEmpty() ? path : proxy, 2).frameAt(at, {kHeight * 4, kHeight});
                if (big && proxy.isEmpty()) m_big.release();
            }
            if (!model) if (const auto t = inputLut(colour, false)) im = applyLut(im, *t).convertToFormat(QImage::Format_RGBA8888_Premultiplied);
            if (im.isNull()) { im = QImage(16, 9, QImage::Format_RGBA8888_Premultiplied); im.fill(Qt::black); }
            QMetaObject::invokeMethod(this, [this, key, im] {
                m_thumbs.insert(key, new QImage(im));
                m_pending.remove(key);
                emit updated();
            }, Qt::QueuedConnection);
        }, ++m_priority);
    }
    // Meanwhile show a neighbour if there is one.
    for (int s = sec - 1; s >= 0 && s > sec - 12; --s)
        if (auto *i = m_thumbs.object(m.path + '|' + m.colour + '|' + QString::number(s))) return *i;
    return {};
}

const std::vector<float> *AssetCache::peaks(const MediaItem &m)
{
    if (auto it = m_peaks.constFind(m.path); it != m_peaks.constEnd()) return &*it;
    const QString key = "w|" + m.path;
    if (!m_pending.contains(key)) {
        m_pending.insert(key);
        m_pool.start([this, path = m.path, d = m.duration] {
            auto v = computePeaks(path, d, [this] { return m_quit.load(); });
            if (m_quit) return;
            QMetaObject::invokeMethod(this, [this, path, v = std::move(v)] { m_peaks.insert(path, v); emit updated(); }, Qt::QueuedConnection);
        }, INT32_MAX);
    }
    return nullptr;
}

} // namespace omc
