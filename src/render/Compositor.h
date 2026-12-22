// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QImage>
#include <QTransform>
#include <memory>
#include <vector>

namespace omc {

struct Layer {
    QImage image;        // RGBA8888_Premultiplied
    QTransform toOutput; // source pixels -> output pixels
    float opacity = 1;
};

class Compositor {
public:
    virtual ~Compositor() = default;
    // Blends layers bottom to top over opaque black. Null image on failure.
    virtual QImage compose(QSize size, const std::vector<Layer> &) = 0;
    virtual QString name() const = 0;

    static std::unique_ptr<Compositor> create(); // Vulkan if possible, CPU otherwise
    static std::unique_ptr<Compositor> createCpu();
    static std::unique_ptr<Compositor> createVulkan(); // null when unavailable
};

} // namespace omc
