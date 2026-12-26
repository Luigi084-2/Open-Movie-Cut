// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ColourSpace.h"
#include "Compositor.h"
#include "Drawing.h"
#include "Renderer3D.h"
#include "media/Media.h"
#include <QHash>
#include <QThreadPool>
#include <map>

namespace omc {

// Turns (project, frame number) into a picture. gather() decodes every visible
// layer in parallel; compose() blends them. The two halves may run on two
// different threads (export pipeline), each on a single thread at a time.
class FrameRenderer {
public:
    explicit FrameRenderer(std::shared_ptr<Compositor> c = Compositor::create());
    ~FrameRenderer();
    std::vector<Item> gather(const Project &, int64_t frame, QSize out);
    QImage compose(QSize out, const std::vector<Item> &, const Finish & = {});
    // For the screen: 8 bits, an HDR project is shown with the highlights compressed.
    QImage render(const Project &p, int64_t f, QSize out) { return compose(out, gather(p, f, out), forScreen(p)); }
    static Finish forScreen(const Project &p) { return p.hdr ? Finish{false, viewLut(View::Sdr)} : Finish{}; }
    void setDeep(bool on) { m_deep = on; } // always read the files in 16 bits
    void setUseProxies(bool on) { m_useProxies = on; } // light copies, for the preview only
    // Quality of the 3D objects. Draft gets finer by itself on a fast computer.
    void setQuality(Quality q, const std::atomic<bool> *cancel = nullptr) { m_quality = q; m_cancel = cancel; }
    bool canBeFiner() const { return m_sawObjects || m_sawDrawn; } // after a draft
    QString backend() const { return m_comp->name(); }
private:
    struct Dec { QString path; std::unique_ptr<VideoDecoder> dec; bool busy = false; uint64_t used = 0; };
    Layer flat(QSize out, const std::vector<Item> &);
    Dec *acquire(const QString &path, double t, bool backwards = false);
    // An edit used as a clip is drawn by a renderer of its own, on the side of gather().
    struct Nested { std::unique_ptr<FrameRenderer> renderer; uint64_t used = 0; };
    QImage nested(const Project &, const Clip &, const MediaItem &, double seconds, QSize out);
    std::map<QString, Nested> m_nested; // by clip
    std::shared_ptr<Compositor> m_nestComp;
    int m_depth = 0;
    std::shared_ptr<Compositor> m_comp;
    std::vector<std::unique_ptr<Dec>> m_decoders;
    QHash<QString, QImage> m_stills;  // stills and titles, keyed by content
    QThreadPool m_pool;
    uint64_t m_tick = 0;
    std::unique_ptr<Renderer3D> m_3d; // made when the first object shows up
    struct Shot { QString key; Quality quality; QImage image; };
    QImage object(const Project &, const Clip &, int64_t frame, QSize out);
    std::vector<Shot> m_shots;        // last pictures of the objects: a still one is drawn once
    QHash<QString, std::shared_ptr<const Mesh>> m_meshes;
    Quality m_quality = Quality::Final;
    const std::atomic<bool> *m_cancel = nullptr;
    double m_draftMs = 1000;
    // Picture drawn between two others: the last ones are kept, a colour change must not cost them again.
    struct Drawn { qint64 a = 0, b = 0; double part = 0; int how = 0; QImage image; uint64_t used = 0; };
    std::vector<Drawn> m_drawn;
    QImage between(const QImage &a, const QImage &b, double part, Fill);
    bool m_sawObjects = false, m_sawDrawn = false;
    bool m_useProxies = false, m_deep = false;
};

} // namespace omc
