// SPDX-License-Identifier: GPL-3.0-or-later
// Microphones and the sound played by the computer.
#pragma once
#include <QString>
#include <QStringList>
#include <memory>

namespace omc {

struct SoundDevices { QStringList microphones, outputs; static SoundDevices list(); };

// One input, delivered as 48 kHz stereo at the pace of our own clock: every sound
// card runs a little fast or slow, the difference is absorbed by resampling.
class AudioInput {
public:
    static constexpr int kRate = 48000;
    AudioInput(const QString &device, bool desktop);  // empty = default device
    explicit AudioInput(int rate);                    // no device: fed by push(), for the tests
    ~AudioInput();
    bool ok() const;
    void push(const float *stereo, int frames);
    void read(double *stereo, int frames);            // silence when nothing comes
    double speed() const;                             // correction applied, 1 = none
private:
    struct Impl;
    std::unique_ptr<Impl> d;
};

} // namespace omc
