// SPDX-License-Identifier: GPL-3.0-or-later
#include "Retime.h"
#include <QCoreApplication>
#include <algorithm>
#include <cmath>

namespace omc {

double rampAt(const Curve &k, double s)
{
    if (k.empty()) return 1;
    if (s <= double(k.front().frame)) return k.front().value;
    if (s >= double(k.back().frame)) return k.back().value;
    const auto b = std::upper_bound(k.begin(), k.end(), s, [](double x, const CurveKey &c) { return x < double(c.frame); }), a = b - 1;
    // In proportion: from 100 % to 25 %, half of the way is 50 %.
    return a->value * std::pow(b->value / a->value, eased((s - double(a->frame)) / double(b->frame - a->frame), a->ease));
}

Retime::Retime(const Clip &c)
{
    const Curve &k = c.ramp;
    if (k.empty()) return;
    m_first = k.front().value; m_last = k.back().value;
    constexpr int kSteps = 64;
    m_table.reserve((k.size() - 1) * kSteps + 1);
    double s = double(k.front().frame), u = s / m_first;
    m_table.push_back({s, u});
    for (size_t i = 1; i < k.size(); ++i) {
        const double from = double(k[i - 1].frame), step = (double(k[i].frame) - from) / kSteps;
        for (int n = 0; n < kSteps; ++n) {
            u += step / rampAt(k, from + (n + .5) * step);
            m_table.push_back({n == kSteps - 1 ? double(k[i].frame) : from + (n + 1) * step, u});
        }
    }
}

double Retime::source(double u) const
{
    if (plain()) return u;
    if (u <= m_table.front().u) return m_table.front().s - (m_table.front().u - u) * m_first;
    if (u >= m_table.back().u) return m_table.back().s + (u - m_table.back().u) * m_last;
    const auto b = std::upper_bound(m_table.begin(), m_table.end(), u, [](double x, const Point &p) { return x < p.u; }), a = b - 1;
    return a->s + (b->s - a->s) * (u - a->u) / (b->u - a->u);
}

double Retime::local(double s) const
{
    if (plain()) return s;
    if (s <= m_table.front().s) return m_table.front().u - (m_table.front().s - s) / m_first;
    if (s >= m_table.back().s) return m_table.back().u + (s - m_table.back().s) / m_last;
    const auto b = std::upper_bound(m_table.begin(), m_table.end(), s, [](double x, const Point &p) { return x < p.s; }), a = b - 1;
    return a->u + (b->u - a->u) * (s - a->s) / (b->s - a->s);
}

double Retime::rate(double u) const
{
    if (plain()) return 1;
    if (u < m_table.front().u) return m_first;
    if (u >= m_table.back().u) return m_last;
    const auto b = std::upper_bound(m_table.begin(), m_table.end(), u, [](double x, const Point &p) { return x < p.u; }), a = b - 1;
    return (b->s - a->s) / (b->u - a->u);
}

QString rampText(const char *s) { return QCoreApplication::translate("Ramp", s); }

const std::vector<RampPreset> &rampPresets()
{
    static const std::vector<RampPreset> v = {
        {"", QT_TRANSLATE_NOOP("Ramp", "Constant")}, {"moment", QT_TRANSLATE_NOOP("Ramp", "Slow moment in the middle")}, {"bullet", QT_TRANSLATE_NOOP("Ramp", "Bullet time (very slow)")},
        {"faster", QT_TRANSLATE_NOOP("Ramp", "Faster and faster")}, {"slower", QT_TRANSLATE_NOOP("Ramp", "Slower and slower")},
        {"rush", QT_TRANSLATE_NOOP("Ramp", "Fast, then normal")}, {"away", QT_TRANSLATE_NOOP("Ramp", "Normal, then fast")}, {"pulse", QT_TRANSLATE_NOOP("Ramp", "In waves")}};
    return v;
}

Curve rampPreset(const QString &id, double from, double to)
{
    Curve c;
    auto key = [&](double at, double v, Ease e = Ease::Smooth) {
        const int64_t f = std::llround(from + (to - from) * at);
        if (c.empty() || f > c.back().frame) c.push_back({f, v, e});
    };
    if (id == "moment") { key(.25, 1); key(.4, .3, Ease::Linear); key(.6, .3); key(.75, 1); }
    else if (id == "bullet") { key(.35, 2); key(.46, .1, Ease::Linear); key(.54, .1); key(.65, 2); }
    else if (id == "faster") { key(0, .5); key(1, 3); }
    else if (id == "slower") { key(0, 3); key(1, .5); }
    else if (id == "rush") { key(.45, 5); key(.65, 1); }
    else if (id == "away") { key(.35, 1); key(.55, 5); }
    else if (id == "pulse") for (int i = 0; i < 7; ++i) key(i / 6.0, i % 2 ? .4 : 2);
    return c;
}

} // namespace omc
