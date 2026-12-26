// SPDX-License-Identifier: GPL-3.0-or-later
// Speed that changes inside a clip. Clip::ramp holds factors of Clip::speed, placed on
// the pictures: its times are positions in the source (frames at Clip::speed), so that
// slowing a moment down never moves the other keys away from their picture.
#pragma once
#include "Model.h"

namespace omc {

class Retime {
public:
    explicit Retime(const Clip &);
    bool plain() const { return m_table.empty(); }
    // u: time of the clip (Clip::in + frame - start); s: position in the source.
    double source(double u) const;
    double local(double s) const;
    double rate(double u) const; // factor of Clip::speed at that time
private:
    struct Point { double s, u; };
    std::vector<Point> m_table;
    double m_first = 1, m_last = 1;
};
constexpr double kMinRamp = 0.05, kMaxRamp = 20;
double rampAt(const Curve &, double s);    // the factor at a position in the source

struct RampPreset { const char *id, *name; };
const std::vector<RampPreset> &rampPresets();
QString rampText(const char *source);
Curve rampPreset(const QString &id, double from, double to); // over these positions; empty: constant

} // namespace omc
