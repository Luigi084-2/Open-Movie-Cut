// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Compositor.h"
#include "media/Media.h"
#include <QHash>
#include <QThreadPool>

namespace omc {

QImage renderTitle(const Clip &, QSize frame);

// Turns (project, frame number) into a picture. gather() decodes every visible
// layer in parallel; compose() blends them. The two halves may run on two
// different threads (export pipeline), each on a single thread at a time.
class FrameRenderer {
public:
    explicit FrameRenderer(std::unique_ptr<Compositor> c = Compositor::create());
    ~FrameRenderer();
    std::vector<Layer> gather(const Project &, int64_t frame, QSize out);
    QImage compose(QSize out, const std::vector<Layer> &l) { return m_comp->compose(out, l); }
    QImage render(const Project &p, int64_t f, QSize out) { return compose(out, gather(p, f, out)); }
    void setUseProxies(bool on) { m_useProxies = on; } // light copies, for the preview only
    QString backend() const { return m_comp->name(); }
private:
    struct Dec { QString path; std::unique_ptr<VideoDecoder> dec; bool busy = false; uint64_t used = 0; };
    Dec *acquire(const QString &path, double t);
    std::unique_ptr<Compositor> m_comp;
    std::vector<std::unique_ptr<Dec>> m_decoders;
    QHash<QString, QImage> m_stills;  // stills and titles, keyed by content
    QThreadPool m_pool;
    uint64_t m_tick = 0;
    bool m_useProxies = false;
};

} // namespace omc
