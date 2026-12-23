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
    void mix(const Project &, int64_t samplePos, int frames, double *out);
private:
    struct Entry { std::unique_ptr<AudioDecoder> dec; std::unique_ptr<Stretch> slow; QString path; int rate = 0; double speed = 1; uint64_t used = 0; SoundFx fx; int64_t next = INT64_MIN; };
    std::map<QString, Entry> m_decoders; // by clip id
    uint64_t m_tick = 0;
    std::vector<double> m_tmp;
    double m_limiter = 0; int64_t m_next = INT64_MIN;
};

} // namespace omc
