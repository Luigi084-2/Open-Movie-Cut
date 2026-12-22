// SPDX-License-Identifier: GPL-3.0-or-later
#include "Compositor.h"
#include <QPainter>

namespace omc {

class CpuCompositor : public Compositor {
public:
    QString name() const override { return "CPU"; }
    QImage compose(QSize size, const std::vector<Layer> &layers) override
    {
        QImage out(size, QImage::Format_RGBA8888_Premultiplied);
        if (out.isNull()) return out;
        out.fill(Qt::black);
        QPainter p(&out);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        for (auto &l : layers) {
            p.setTransform(l.toOutput);
            p.setOpacity(l.opacity);
            p.drawImage(0, 0, l.image);
        }
        return out;
    }
};

std::unique_ptr<Compositor> Compositor::createCpu() { return std::make_unique<CpuCompositor>(); }

std::unique_ptr<Compositor> Compositor::create()
{
    if (!qEnvironmentVariableIsSet("OMC_NO_VULKAN"))
        if (auto v = createVulkan()) return v;
    return createCpu();
}

} // namespace omc
