// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace omc {

// Anything that gives sound at any position: interleaved stereo, silent where there is nothing.
struct SoundSource {
    virtual ~SoundSource() = default;
    virtual void read(int64_t pos, int frames, double *out) = 0;
};

} // namespace omc
