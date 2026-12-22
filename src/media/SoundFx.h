// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Effects.h"
#include <functional>
#include <vector>

namespace omc {

// Sound effects of one clip, in 64-bit floating point:
// low cut, high cut, 5-band equaliser, noise gate, compressor, reverb, gain, pan.
class SoundFx {
public:
    void reset();
    void process(const Sound &, int rate, double *stereo, int frames);
private:
    struct Biquad {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z[2][2] = {};
        double run(int ch, double x) { const double y = b0 * x + z[ch][0]; z[ch][0] = b1 * x - a1 * y + z[ch][1]; z[ch][1] = b2 * x - a2 * y; return y; }
    };
    struct Comb { std::vector<double> buf; size_t pos = 0; double store = 0; };
    void design(const Sound &, int rate);
    Sound m_sound; int m_rate = 0; bool m_ready = false;
    std::vector<Biquad> m_filters;
    double m_gateEnv = 0, m_gateGain = 1, m_compEnv = 0; int m_hold = 0;
    std::vector<Comb> m_combs[2], m_all[2];
};

// Integrated loudness (ITU-R BS.1770-4) of part of a file, and its sample peak.
struct Loudness { double lufs = -120, peakDb = -120; bool ok = false; };
Loudness measureLoudness(const QString &path, double fromSeconds, double seconds, const std::function<bool()> &cancelled);

} // namespace omc
