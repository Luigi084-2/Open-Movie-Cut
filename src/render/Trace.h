// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace omc::fx {
// Chosen once, for the best this processor can do.
// Rows [y0, y1) of the picture on the processor. out: RGBA8, premultiplied.
void traceRows(const float *geometry, const float *params, int width, int y0, int y1, uint8_t *out, long long stride);
// Nearest triangle along a ray given in world space; pose 0. Returns the surface or -1.
int traceRay(const float *geometry, const float *params, const float origin[3], const float dir[3], float &t);
}
