// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Model.h"
#include <QImage>
#include <QTransform>
#include <vector>

namespace omc {

// One particle as it is at a frame, in output pixels.
struct Speck { double x, y, dx, dy, size, angle, flip, alpha; float r, g, b; };
std::vector<Speck> particlesAt(const Project &, const Clip &, int64_t frame, QSize out);
// Premultiplied; light has no alpha of its own, so that it adds up with what is below.
QImage renderParticles(const Project &, const Clip &, int64_t frame, QSize out, bool deep);

} // namespace omc
