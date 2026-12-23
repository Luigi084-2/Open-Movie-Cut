// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Compositor.h"

namespace omc {
// Small, very soft copy of a picture, stretched back by the shaders: a wide blur at the cost of a small one.
// bright > 0 keeps only what is lighter than that, for a glow. Cached for the last pictures.
std::shared_ptr<const SoftImage> softImage(const QImage &, double radius, float bright = 0);
} // namespace omc
