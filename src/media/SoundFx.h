// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "SoundSource.h"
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

// Reads a sound faster or slower without changing its pitch (WSOLA): small overlapping pieces are
// picked where they fit the previous one best. Positions are in the new time. Not thread-safe.
class AudioDecoder;
class Stretch : public SoundSource {
public:
    // where: sample of the source for a sample of the result, growing.
    Stretch(SoundSource &, int rate, std::function<double(double)> where);
    void read(int64_t pos, int frames, double *out) override;
private:
    void block(int64_t k);                     // fills m_block with block k
    const double *input(int64_t from, int n);  // samples of the file, from its own small store
    SoundSource &m_dec;
    const std::function<double(double)> m_where;
    const int m_hop, m_search, m_step;
    int64_t m_k = INT64_MIN, m_prev = 0;       // last block made, where its piece started in the file
    std::vector<double> m_block, m_store, m_want, m_window;
    int64_t m_at = 0;                          // position of m_store[0]
};

// Like a tape whose speed changes: the pitch follows.
class Tape : public SoundSource {
public:
    Tape(SoundSource &s, std::function<double(double)> where) : m_source(s), m_where(std::move(where)) {}
    void read(int64_t pos, int frames, double *out) override;
private:
    SoundSource &m_source;
    const std::function<double(double)> m_where;
    std::vector<double> m_store;
};

// The same sound, last sample first. end: length of the source.
class Backwards : public SoundSource {
public:
    Backwards(SoundSource &s, int64_t end) : m_source(s), m_end(end) {}
    void read(int64_t pos, int frames, double *out) override;
private:
    static constexpr int kBlock = 32768; // files are read forwards, in pieces
    SoundSource &m_source;
    const int64_t m_end;
    std::vector<double> m_block; int64_t m_at = INT64_MIN;
};

} // namespace omc
