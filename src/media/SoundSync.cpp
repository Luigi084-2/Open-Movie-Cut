// SPDX-License-Identifier: GPL-3.0-or-later
#include "SoundSync.h"
#include "Media.h"
#include <algorithm>
#include <cmath>
#include <atomic>
#include <complex>
#include <future>

namespace omc {
namespace {

using Cx = std::complex<double>;

void fft(std::vector<Cx> &a, bool inverse) // radix 2, in place
{
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    std::vector<Cx> w(n / 2);
    for (size_t i = 0; i < n / 2; ++i) w[i] = std::polar(1.0, (inverse ? 2 : -2) * 3.14159265358979323846 * double(i) / double(n));
    for (size_t len = 2; len <= n; len <<= 1)
        for (size_t i = 0; i < n; i += len)
            for (size_t k = 0; k < len / 2; ++k) {
                const Cx u = a[i + k], v = a[i + k + len / 2] * w[k * (n / len)];
                a[i + k] = u + v; a[i + k + len / 2] = u - v;
            }
    if (inverse) for (auto &x : a) x /= double(n);
}

size_t roomFor(size_t n) { size_t s = 1; while (s < n) s <<= 1; return s; }

// r[k] = sum of a[i + k] b[i]; negative k at the end.
std::vector<double> correlate(const std::vector<float> &a, const std::vector<float> &b, bool whiten = false)
{
    const size_t n = roomFor(a.size() + b.size());
    std::vector<Cx> f(n); // both real signals in one transform
    for (size_t i = 0; i < a.size(); ++i) f[i].real(a[i]);
    for (size_t i = 0; i < b.size(); ++i) f[i].imag(b[i]);
    fft(f, false);
    std::vector<Cx> r(n);
    for (size_t i = 0; i < n; ++i) {
        const Cx p = f[i], q = std::conj(f[(n - i) % n]);
        const Cx x = (p + q) * 0.5, y = (p - q) * Cx(0, -0.5);
        r[i] = x * std::conj(y);
        if (whiten) r[i] /= std::sqrt(std::abs(r[i])) + 1e-12;
    }
    fft(r, true);
    std::vector<double> out(n);
    for (size_t i = 0; i < n; ++i) out[i] = r[i].real();
    return out;
}

constexpr int kRate = 16000;

} // namespace

SoundPrint soundPrint(const QString &path, const std::function<bool()> &cancelled)
{
    SoundPrint s;
    MediaItem m;
    if (!probeMedia(path, m, nullptr) || !m.hasAudio) return s;
    AudioDecoder d(path, kRate, false);
    if (!d.valid()) return s;
    s.duration = m.duration;
    constexpr int step = kRate / kPrintRate;
    std::vector<double> buf(size_t(kRate) * 2);
    double low = 0, mid = 0, last[3] = {-12, -12, -12};
    const int64_t total = int64_t(m.duration * kRate);
    for (int64_t pos = 0; pos < total; pos += kRate) {
        if (cancelled && cancelled()) return {};
        d.read(pos, kRate, buf.data());
        for (int i = 0; i < kRate && pos + i < total; i += step) {
            double e[3] = {};
            for (int k = i; k < i + step; ++k) { // three bands: a phone and a studio microphone do not hear the same bass
                const double v = (buf[size_t(k) * 2] + buf[size_t(k) * 2 + 1]) / 2;
                low += (v - low) * 0.11; mid += (v - mid) * 0.55; // 300 Hz, 2 kHz
                const double b[3] = {low, mid - low, v - mid};
                for (int j = 0; j < 3; ++j) e[j] += b[j] * b[j];
            }
            for (int j = 0; j < 3; ++j) {
                const double l = std::log(e[j] / step + 1e-8);
                s.bands[j].push_back(float(std::max(0.0, l - last[j]))); // only what gets louder
                last[j] = l;
            }
        }
    }
    for (auto &b : s.bands) { // same weight for a quiet and a loud recording
        double mean = 0, power = 0;
        for (float v : b) mean += v;
        mean /= double(std::max<size_t>(1, b.size()));
        for (float &v : b) { v -= float(mean); power += double(v) * v; }
        const float k = power > 0 ? float(1 / std::sqrt(power / double(b.size()))) : 0;
        for (float &v : b) v *= k;
    }
    return s;
}

SyncResult align(const SoundPrint &a, const SoundPrint &b)
{
    SyncResult r;
    if (a.empty() || b.empty()) return r;
    std::vector<double> sum;
    for (int j = 0; j < 3; ++j) {
        const auto c = correlate(a.bands[j], b.bands[j]);
        if (sum.empty()) sum.resize(c.size());
        for (size_t i = 0; i < c.size(); ++i) sum[i] += c[i];
    }
    const int64_t n = int64_t(sum.size()), na = int64_t(a.bands[0].size()), nb = int64_t(b.bands[0].size());
    // A long overlap adds up more than a short one by chance alone: compare with that chance.
    auto score = [&](int64_t lag) {
        const double overlap = double(std::min(na, lag + nb) - std::max<int64_t>(0, lag));
        return overlap < kPrintRate ? 0.0 : sum[size_t((lag + n) % n)] / std::sqrt(overlap + 4 * kPrintRate);
    };
    int64_t best = 0; double top = 0;
    for (int64_t lag = -nb + 1; lag < na; ++lag) if (const double s = score(lag); s > top) { top = s; best = lag; }
    double second = 1e-9;
    for (int64_t lag = -nb + 1; lag < na; ++lag) if (std::abs(lag - best) > kPrintRate / 5) second = std::max(second, score(lag));
    r.offset = double(best) / kPrintRate;
    r.confidence = top / second;
    r.found = top > 6 && r.confidence > 1.25;
    return r;
}

SyncResult refine(const QString &pa, const QString &pb, SyncResult r)
{
    if (!r.found) return r;
    AudioDecoder a(pa, kRate, false), b(pb, kRate, false);
    MediaItem ma, mb;
    if (!a.valid() || !b.valid() || !probeMedia(pa, ma, nullptr) || !probeMedia(pb, mb, nullptr)) return r;
    const double from = std::max(0.0, r.offset), to = std::min(ma.duration, r.offset + mb.duration);
    const int n = int(std::min(8.0, to - from) * kRate);
    if (n < kRate) return r;
    // Several places in the overlap: the most convincing one decides.
    double best = 0, shift = 0;
    std::vector<double> buf(size_t(n) * 2);
    auto mono = [&](AudioDecoder &d, double t) {
        d.read(std::llround(t * kRate), n, buf.data());
        std::vector<float> v(static_cast<size_t>(n));
        for (int i = 0; i < n; ++i) v[size_t(i)] = float(buf[size_t(i) * 2] + buf[size_t(i) * 2 + 1]);
        return v;
    };
    for (int place = 0; place < 4; ++place) {
        const double t = from + (to - from - double(n) / kRate) * place / 3;
        const auto c = correlate(mono(a, t), mono(b, t - r.offset), true);
        const int reach = kRate / 50; // 20 ms around the first estimate
        double top = 0, power = 0; int at = 0;
        for (int k = -reach; k <= reach; ++k) { const double v = c[size_t((k + int64_t(c.size())) % int64_t(c.size()))]; power += v * v; if (v > top) { top = v; at = k; } }
        const double quality = top / std::sqrt(power / (2 * reach + 1) + 1e-30);
        if (quality > best) { best = quality; shift = double(at) / kRate; }
    }
    if (best > 5) r.offset += shift;
    return r;
}

std::vector<Placed> alignAll(const std::vector<QString> &paths, const std::function<bool()> &cancelled, const std::function<void(int)> &progress)
{
    std::vector<Placed> out(paths.size());
    std::vector<std::future<SoundPrint>> jobs;
    std::atomic<int> done{0};
    for (auto &p : paths) jobs.push_back(std::async(std::launch::async, [&] { auto s = soundPrint(p, cancelled); if (progress) progress(++done); return s; }));
    std::vector<SoundPrint> prints;
    for (auto &j : jobs) prints.push_back(j.get());
    size_t ref = paths.size();
    for (size_t i = 0; i < prints.size(); ++i) if (!prints[i].empty() && (ref == paths.size() || prints[i].duration > prints[ref].duration)) ref = i;
    if (ref == paths.size() || (cancelled && cancelled())) return out;
    out[ref].found = true;
    // A camera that shares nothing with the longest file may still share something with another one.
    for (bool more = true; more;) {
        more = false;
        for (size_t i = 0; i < paths.size() && !(cancelled && cancelled()); ++i) {
            if (out[i].found || prints[i].empty()) continue;
            SyncResult best; size_t with = 0;
            for (size_t k = 0; k < paths.size(); ++k) if (out[k].found) if (const auto r = align(prints[k], prints[i]); r.found && r.confidence > best.confidence) { best = r; with = k; }
            if (!best.found) continue;
            out[i] = {out[with].offset + refine(paths[with], paths[i], best).offset, true};
            more = true;
        }
    }
    return out;
}

} // namespace omc
