// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Media.h"
#include "SoundFx.h"
#include <map>

namespace omc {

// Mixes the audio tracks of a project. One instance per thread.
class AudioMixer {
public:
    // Interleaved stereo at p.sampleRate, limited to -1..1. An untouched clip at
    // the project rate goes through unchanged, down to the last of its 32 bits.
    // limit: off for an edit inside another one, which is limited at the end.
    void mix(const Project &, int64_t samplePos, int frames, double *out, bool limit = true);
private:
    struct Nested;
    // file or nested edit -> backwards -> speed; `last` is the end of the chain
    struct Entry { std::unique_ptr<SoundSource> dec, back, slow; SoundSource *last = nullptr; Nested *nested = nullptr; QString path; int rate = 0; double speed = 1, mirror = -1; bool pitch = true; Curve ramp; Rational fps; uint64_t used = 0; SoundFx fx; int64_t next = INT64_MIN; };
    std::map<QString, Entry> m_decoders; // by clip id
    uint64_t m_tick = 0;
    std::vector<double> m_tmp;
    double m_limiter = 0; int64_t m_next = INT64_MIN;
};

} // namespace omc
