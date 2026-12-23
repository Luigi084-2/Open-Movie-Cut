// SPDX-License-Identifier: GPL-3.0-or-later
#include "ColourSpace.h"
#include "core/Parallel.h"
#include <QHash>
#include <algorithm>
#include <cmath>
#include <functional>
#include <mutex>

namespace omc {
namespace {

using M3 = double[9];
// Primaries of each source to Rec.2020 (all of them share the D65 white).
const M3 k2020 = {1, 0, 0, 0, 1, 0, 0, 0, 1};
const M3 k709 = {0.627404, 0.329283, 0.043313, 0.069097, 0.919540, 0.011362, 0.016391, 0.088013, 0.895595};
const M3 kSGamut3Cine = {0.960046, 0.119533, -0.079579, -0.052239, 1.264306, -0.212066, -0.028841, -0.059521, 1.088361};
const M3 kSGamut3 = {1.118857, -0.059832, -0.059025, -0.033120, 1.185737, -0.152617, -0.008245, -0.027038, 1.035283};
const M3 kVGamut = {1.076352, -0.013145, -0.063208, -0.031861, 1.151052, -0.119191, -0.007932, -0.034803, 1.042735};
const M3 kAwg3 = {0.990689, 0.092540, -0.083229, 0.046632, 1.187527, -0.234159, 0.001403, -0.094602, 1.093199};
const M3 kAwg4 = {1.119469, -0.055196, -0.064273, -0.058484, 1.176735, -0.118250, 0.001547, -0.031135, 1.029588};
const M3 kCinema = {1.138736, -0.026769, -0.111968, -0.055208, 1.315573, -0.260366, -0.007659, -0.257698, 1.265357};
const M3 kDji = {1.016715, 0.064879, -0.081625, 0.025031, 1.183874, -0.208871, -0.017910, -0.109742, 1.127409};
const M3 kRed = {1.180431, -0.094040, -0.086392, -0.028017, 1.311442, -0.283424, -0.074360, -0.362077, 1.436437};
const M3 kBmd = {0.953332, 0.104138, -0.057470, 0.028371, 1.197756, -0.226126, -0.028506, -0.113339, 1.141845};
const M3 k2020To709 = {1.660491, -0.587641, -0.072850, -0.124550, 1.132900, -0.008349, -0.018151, -0.100579, 1.118730};

double p10(double x) { return std::pow(10.0, x); }

double slog3(double v) { return v >= 171.2102946929 / 1023 ? p10((v * 1023 - 420) / 261.5) * 0.19 - 0.01 : (v * 1023 - 95) * 0.01125 / (171.2102946929 - 95); }
double vlog(double v) { return v < 0.181 ? (v - 0.125) / 5.6 : p10((v - 0.598206) / 0.241514) - 0.00873; }
double logc3(double v) { return v > 5.367655 * 0.010591 + 0.092809 ? (p10((v - 0.385537) / 0.247190) - 0.052272) / 5.555556 : (v - 0.092809) / 5.367655; }
double logc4(double v)
{
    const double a = (262144.0 - 16) / 117.45, b = (1023.0 - 95) / 1023, c = 95.0 / 1023;
    const double s = 7 * std::log(2.0) * std::exp2(7 - 14 * c / b) / (a * b), t = (std::exp2(14 * (-c / b) + 6) - 64) / a;
    return v < 0 ? v * s + t : (std::exp2(14 * (v - c) / b + 6) - 64) / a;
}
double clog2(double v) { return 0.9 * (v < 0.092864125 ? -(p10((0.092864125 - v) / 0.24136077) - 1) / 87.099375 : (p10((v - 0.092864125) / 0.24136077) - 1) / 87.099375); }
double clog3(double v)
{
    return 0.9 * (v < 0.097465473 ? -(p10((0.12783901 - v) / 0.36726845) - 1) / 14.98325 : v <= 0.15277891 ? (v - 0.12512219) / 1.9754798 : (p10((v - 0.12240537) / 0.36726845) - 1) / 14.98325);
}
double dlog(double v) { return v <= 0.14 ? (v - 0.0929) / 6.025 : (p10(3.89616 * v - 2.27752) - 0.0108) / 0.9892; }
double flog(double v) { return v < 0.100537775223865 ? (v - 0.092864) / 8.735631 : (p10((v - 0.790453) / 0.344676) - 0.009468) / 0.555556; }
double flog2(double v) { return v < 0.100686685370811 ? (v - 0.092864) / 8.799461 : (p10((v - 0.384316) / 0.245281) - 0.064829) / 5.555556; }
double nlog(double v) { return v < 452.0 / 1023 ? std::pow(v / (650.0 / 1023), 3) - 0.0075 : std::exp((v - 619.0 / 1023) / (150.0 / 1023)); }
double applelog(double v)
{
    const double r0 = -0.05641088, c = 47.28711236, pt = c * (0.01 - r0) * (0.01 - r0);
    return v >= pt ? std::exp2((v - 0.69336945) / 0.08550479) - 0.00964052 : std::sqrt(std::max(0.0, v) / c) + r0;
}
double log3g10(double v) { return v < 0 ? v / 15.1927 - 0.01 : (p10(v / 0.224282) - 1) / 155.975327 - 0.01; }
double bmd5(double v) { return v < 8.283605932402494 * 0.005 + 0.09246575342465753 ? (v - 0.09246575342465753) / 8.283605932402494 : std::exp((v - 0.5300133392291939) / 0.08692876065491224) - 0.005494072432257808; }
double cct(double v) { return v <= 0.155251141552511 ? (v - 0.0729055341958355) / 10.5402377416545 : std::exp2(v * 17.52 - 9.72); }

double pqToNits(double v)
{
    const double p = std::pow(std::max(0.0, v), 1 / 78.84375);
    return 10000 * std::pow(std::max(0.0, p - 0.8359375) / (18.8515625 - 18.6875 * p), 1 / 0.1593017578125);
}
double nitsToPq(double n)
{
    const double y = std::pow(std::clamp(n / 10000, 0.0, 1.0), 0.1593017578125);
    return std::pow((0.8359375 + 18.8515625 * y) / (1 + 18.6875 * y), 78.84375);
}
constexpr double kA = 0.17883277, kB = 0.28466892, kC = 0.55991073;
double hlgToScene(double v) { return v <= 0.5 ? v * v / 3 : (std::exp((v - kC) / kA) + kB) / 12; }
double sceneToHlg(double e) { return e <= 1.0 / 12 ? std::sqrt(3 * std::max(0.0, e)) : kA * std::log(12 * e - kB) + kC; }

constexpr double kWhite = 203; // cd/m2 of a white sheet of paper in HDR (BT.2408)
double luma2020(const double *c) { return 0.2627 * c[0] + 0.6780 * c[1] + 0.0593 * c[2]; }

void hlgToLight(const double *v, double *x) // paper white = 1, display of 1000 cd/m2
{
    double e[3];
    for (int i = 0; i < 3; ++i) e[i] = hlgToScene(v[i]);
    const double k = 1000 / kWhite * std::pow(std::max(1e-9, luma2020(e)), 0.2);
    for (int i = 0; i < 3; ++i) x[i] = e[i] * k;
}
void lightToHlg(const double *x, double *v)
{
    double d[3];
    for (int i = 0; i < 3; ++i) d[i] = std::max(0.0, x[i] * kWhite / 1000);
    const double k = std::pow(std::max(1e-9, luma2020(d)), (1 - 1.2) / 1.2);
    for (int i = 0; i < 3; ++i) v[i] = std::clamp(sceneToHlg(d[i] * k), 0.0, 1.0);
}

void mul(const double *m, const double *a, double *o)
{
    const double t[3] = {a[0], a[1], a[2]};
    for (int i = 0; i < 3; ++i) o[i] = m[i * 3] * t[0] + m[i * 3 + 1] * t[1] + m[i * 3 + 2] * t[2];
}

struct Def { SourceColour s; double (*curve)(double); const double *gamut; };
const Def kDefs[] = {
    {{"rec709", QT_TRANSLATE_NOOP("SourceColour", "Standard (Rec.709)")}, nullptr, k709},
    {{"hlg", QT_TRANSLATE_NOOP("SourceColour", "HDR HLG (phones, television)")}, nullptr, k2020},
    {{"pq", QT_TRANSLATE_NOOP("SourceColour", "HDR10 / PQ")}, nullptr, k2020},
    {{"slog3cine", "Sony S-Log3 / S-Gamut3.Cine"}, slog3, kSGamut3Cine}, {{"slog3", "Sony S-Log3 / S-Gamut3"}, slog3, kSGamut3},
    {{"clog3", "Canon Log 3 / Cinema Gamut"}, clog3, kCinema}, {{"clog2", "Canon Log 2 / Cinema Gamut"}, clog2, kCinema},
    {{"vlog", "Panasonic V-Log"}, vlog, kVGamut}, {{"nlog", "Nikon N-Log"}, nlog, k2020},
    {{"flog", "Fujifilm F-Log"}, flog, k2020}, {{"flog2", "Fujifilm F-Log2"}, flog2, k2020},
    {{"dlog", "DJI D-Log"}, dlog, kDji}, {{"applelog", "Apple Log (iPhone)"}, applelog, k2020},
    {{"logc3", "ARRI LogC3"}, logc3, kAwg3}, {{"logc4", "ARRI LogC4"}, logc4, kAwg4},
    {{"log3g10", "RED Log3G10"}, log3g10, kRed}, {{"bmd5", "Blackmagic Film Gen 5"}, bmd5, kBmd},
    {{"linear", QT_TRANSLATE_NOOP("SourceColour", "Linear light (EXR)")}, cct, k709},
};
const Def &def(const QString &id)
{
    for (auto &d : kDefs) if (id == d.s.id) return d;
    return kDefs[0];
}

// Highlights roll off instead of clipping: identity up to the knee, then a curve that reaches the peak.
double shoulder(double s, double knee, double peak)
{
    return s <= knee ? s : knee + (peak - knee) * (1 - std::exp(-(s - knee) / (peak - knee)));
}

std::shared_ptr<const Lut> table(const std::function<void(const double *, double *)> &fn)
{
    constexpr int n = kInputGrid;
    auto l = std::make_shared<Lut>(size_t(n) * n * n * 3);
    parallelFor(n, [&](int b) {
        float *d = l->data() + size_t(b) * n * n * 3;
        for (int g = 0; g < n; ++g) for (int r = 0; r < n; ++r, d += 3) {
            const double in[3] = {double(r) / (n - 1), double(g) / (n - 1), double(b) / (n - 1)};
            double o[3];
            fn(in, o);
            for (int i = 0; i < 3; ++i) d[i] = float(o[i]);
        }
    });
    return l;
}

} // namespace

const std::vector<SourceColour> &sourceColours()
{
    static const std::vector<SourceColour> v = [] { std::vector<SourceColour> r; for (auto &d : kDefs) r.push_back(d.s); return r; }();
    return v;
}

double cameraToLinear(const QString &id, double v) { const auto &d = def(id); return d.curve ? d.curve(v) : std::pow(v, 2.4); }

void convertColour(const QString &id, bool hdr, const double in[3], double out[3])
{
    const Def &d = def(id);
    const bool same = hdr ? id == "hlg" : &d == &kDefs[0];
    if (same) { std::copy_n(in, 3, out); return; }
    double x[3];
    if (d.curve) for (int i = 0; i < 3; ++i) x[i] = d.curve(in[i]);
    else if (id == "hlg") hlgToLight(in, x);
    else if (id == "pq") for (int i = 0; i < 3; ++i) x[i] = pqToNits(in[i]) / kWhite;
    else for (int i = 0; i < 3; ++i) x[i] = std::pow(in[i], 2.4);
    mul(d.gamut, x, x);
    if (!hdr) mul(k2020To709, x, x);
    // Colours outside the target: less saturated, just enough to fit, brightest channel unchanged.
    const double top = std::max({x[0], x[1], x[2]}), lo = std::min({x[0], x[1], x[2]});
    if (top <= 0) x[0] = x[1] = x[2] = 0;
    else if (lo < 0) for (int i = 0; i < 3; ++i) x[i] = std::max(0.0, top - (top - x[i]) * (top / (top - lo)));
    // Cameras record a scene: the television curve gives it the contrast of a display.
    const double peak = hdr ? std::pow(1000 / kWhite, 1 / 2.4) : 1;
    const double knee = !hdr ? 0.75 : d.curve ? 1.3 : 1.75;
    double v[3];
    for (int i = 0; i < 3; ++i) v[i] = d.curve ? (x[i] < 0.018 ? 4.5 * x[i] : 1.099 * std::pow(x[i], 0.45) - 0.099) : std::pow(x[i], 1 / 2.4);
    // Channel by channel, bright colours turn white like on film but shift in hue; together, they keep it. Half of each.
    const double brightest = std::max({v[0], v[1], v[2], 1e-9}), together = shoulder(brightest, knee, peak) / brightest;
    for (int i = 0; i < 3; ++i) {
        const double s = 0.5 * (shoulder(v[i], knee, peak) + v[i] * together);
        x[i] = hdr ? std::pow(s, 2.4) : std::clamp(s, 0.0, 1.0);
    }
    if (hdr) lightToHlg(x, out); else std::copy_n(x, 3, out);
}

void signalToLight(bool hdr, const double in[3], double out[3])
{
    double x[3];
    if (hdr) { hlgToLight(in, x); for (double &v : x) v = std::pow(std::max(0.0, v), 1 / 2.4); }
    else std::copy_n(in, 3, x);
    const double peak = hdr ? std::pow(1000 / kWhite, 1 / 2.4) : 1, knee = hdr ? 1.3 : 0.75;
    for (double &s : x) {
        if (s > knee) s = knee - (peak - knee) * std::log(1 - std::min(0.9995, (s - knee) / (peak - knee))); // undoes the roll-off
        s = s < 0.081 ? s / 4.5 : std::pow((s + 0.099) / 1.099, 1 / 0.45);
    }
    if (hdr) mul(k2020To709, x, x);
    std::copy_n(x, 3, out);
}

std::shared_ptr<const Lut> inputLut(const QString &source, bool hdr)
{
    static std::mutex m;
    static QHash<QString, std::shared_ptr<const Lut>> cache;
    const QString id = def(source).s.id;
    if (id == (hdr ? "hlg" : "rec709")) return {};
    std::lock_guard l(m);
    auto &e = cache[id + (hdr ? "|1" : "|0")];
    if (!e) e = table([&](const double *i, double *o) { convertColour(id, hdr, i, o); });
    return e;
}

std::shared_ptr<const Lut> viewLut(View v)
{
    if (v == View::Sdr) return inputLut("hlg", false);
    static const auto pq = table([](const double *i, double *o) {
        double x[3];
        hlgToLight(i, x);
        for (int k = 0; k < 3; ++k) o[k] = nitsToPq(x[k] * kWhite);
    });
    return pq;
}

float packLinear(float x)
{
    if (!(x > -1)) x = 0; // NaN too
    return x <= 0.0078125f ? std::clamp(10.5402377416545f * x + 0.0729055341958355f, 0.f, 1.f) : std::min(1.f, (std::log2(x) + 9.72f) / 17.52f);
}

QImage applyLut(const QImage &src, const Lut &lut, bool opaque)
{
    const bool deep = src.depth() == 64;
    const auto plain = deep ? QImage::Format_RGBA64 : QImage::Format_RGBA8888;
    const QImage in = opaque ? QImage(src.constBits(), src.width(), src.height(), src.bytesPerLine(), plain) : src.convertToFormat(plain);
    QImage out(in.size(), in.format());
    if (in.isNull() || out.isNull()) return {};
    constexpr int n = kInputGrid;
    uchar *bits = out.bits();
    const auto stride = out.bytesPerLine();
    parallelFor(in.height(), [&](int y) {
        const uchar *s8 = in.constScanLine(y); uchar *d8 = bits + y * stride;
        const auto *s16 = reinterpret_cast<const quint16 *>(s8); auto *d16 = reinterpret_cast<quint16 *>(d8);
        const float top = deep ? 65535.f : 255.f, k = float(n - 1) / top;
        for (int x = 0; x < in.width() * 4; x += 4) {
            float c[3], f[3]; size_t at = 0, step[3] = {3, size_t(n) * 3, size_t(n) * n * 3};
            for (int i = 0; i < 3; ++i) { c[i] = (deep ? float(s16[x + i]) : float(s8[x + i])) * k; const int j = std::min(n - 2, int(c[i])); f[i] = c[i] - float(j); at += size_t(j) * step[i]; }
            for (size_t i = 0; i < 3; ++i) {
                const float *p = lut.data() + at + i;
                auto line = [&](size_t o) { return p[o] + (p[o + step[0]] - p[o]) * f[0]; };
                const float a = line(0) + (line(step[1]) - line(0)) * f[1], b = line(step[2]) + (line(step[2] + step[1]) - line(step[2])) * f[1];
                const float v = (a + (b - a) * f[2]) * top + .5f;
                if (deep) d16[x + int(i)] = quint16(v); else d8[x + int(i)] = uchar(v);
            }
            if (deep) d16[x + 3] = opaque ? 65535 : s16[x + 3]; else d8[x + 3] = opaque ? 255 : s8[x + 3];
        }
    });
    return out.convertToFormat(deep ? QImage::Format_RGBA64_Premultiplied : QImage::Format_RGBA8888_Premultiplied);
}

} // namespace omc
