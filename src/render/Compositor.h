// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Effects.h"
#include <QImage>
#include <QTransform>
#include <memory>
#include <vector>

namespace omc {

constexpr int kParams = 500;                     // see effects.glsl
using Lut = std::vector<float>;                  // size^3 RGB triplets, red fastest

struct SoftImage { int w = 0, h = 0; Lut px; };    // RGBA, see Soft.h

struct Layer {
    QImage image;        // RGBA8888_Premultiplied or RGBA64_Premultiplied
    QTransform toOutput; // source pixels -> output pixels
    float opacity = 1;
    std::vector<float> params;                   // empty, or kParams values
    std::shared_ptr<const Lut> lut;              // of the grade
    std::shared_ptr<const Lut> input;            // colours of the source, see ColourSpace.h
    std::shared_ptr<const SoftImage> soft[2];    // wide blur, glow
    Fx fx;                                       // needed once more when the picture is known late
};

// One layer, or the two sides of a transition.
struct Item {
    Layer a, b;                                  // b is used by transitions only; a null image is transparent
    int transition = -1;
    float progress = 0, dx = 0, dy = 0;
    bool adjust = false;                         // no picture of its own: a is applied to everything below
    int blend = 0;                               // Blend
    // Cut out by this picture; resolved by FrameRenderer::compose, a compositor never sees it.
    int matte = 0;                               // Matte
    std::shared_ptr<std::vector<Item>> by;
};

// What comes out: 8 or 16 bits per channel, and a last conversion of the colours.
struct Finish { bool deep = false; std::shared_ptr<const Lut> view; };

class Compositor {
public:
    virtual ~Compositor() = default;
    // Blends items bottom to top over black (16 bits: over nothing, the alpha is kept). Null image on failure.
    virtual QImage compose(QSize size, const std::vector<Item> &, const Finish & = {}) = 0;
    virtual QString name() const = 0;

    static std::unique_ptr<Compositor> create(); // Vulkan if possible, CPU otherwise
    static std::unique_ptr<Compositor> createCpu();
    static std::unique_ptr<Compositor> createVulkan(); // null when unavailable
protected:
    static bool mixes(const std::vector<Item> &v) { for (auto &i : v) if (i.blend) return true; return false; }
    static void opaque(QImage &); // the alpha was only needed by the blend modes
};

} // namespace omc
