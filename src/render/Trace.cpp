// SPDX-License-Identifier: GPL-3.0-or-later
// trace.glsl compiled for the processor: once for any 64-bit PC, and once more
// (TraceAvx2.cpp) for those with AVX2. Everything here lives in a namespace of
// its own, so the linker can never mix the two.
#include <cmath>
#include <cstdint>
#ifdef OMC_AVX2
#define fx fx_avx2
#endif
#include "Glsl.h"
#include "Trace.h"
#include <cstring>

namespace omc::fx {
namespace {
thread_local const float *t_geo = nullptr, *t_par = nullptr;
inline float G(int i) { return t_geo[i]; }
inline int GI(int i) { int v; std::memcpy(&v, t_geo + i, 4); return v; }
inline float P(int i) { return t_par[i]; }
inline int PI(int i) { int v; std::memcpy(&v, t_par + i, 4); return v; }
#define INOUT(T) T &
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4244 4305 4100 4190)
#endif
#include "trace.glsl"
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
}

void traceRowsHere(const float *geo, const float *par, int w, int y0, int y1, uint8_t *out, long long stride)
{
    t_geo = geo; t_par = par;
    for (int y = y0; y < y1; ++y) {
        uint8_t *d = out + y * stride;
        for (int x = 0; x < w; ++x, d += 4) {
            const vec4 c = pixel(vec2(float(x), float(y)));
            auto b = [](float v) { return uint8_t(clamp(v, 0.f, 1.f) * 255.f + 0.5f); };
            d[0] = b(c.x); d[1] = b(c.y); d[2] = b(c.z); d[3] = b(c.w);
        }
    }
}

int traceRayHere(const float *geo, const float *par, const float o[3], const float d[3], float &t)
{
    t_geo = geo; t_par = par;
    const Hit h = trace(vec3(o[0], o[1], o[2]), vec3(d[0], d[1], d[2]), 0, 1e6f, false);
    if (h.tri < 0) return -1;
    t = h.t;
    return GI(PI(kInst + 1) + h.tri * 20 + 18);
}

#if defined(OMC_HAS_AVX2) && !defined(__x86_64__) && !defined(_M_X64)
#undef OMC_HAS_AVX2 // the other half of a universal build
#endif
#ifndef OMC_AVX2
} // namespace omc::fx
#if defined(OMC_HAS_AVX2)
#if defined(_MSC_VER)
#include <intrin.h>
#endif
namespace omc::fx_avx2 {
void traceRowsHere(const float *, const float *, int, int, int, uint8_t *, long long);
}
#endif
namespace omc::fx {
#if defined(OMC_HAS_AVX2)
static bool avx2()
{
#if defined(_MSC_VER)
    int r[4];
    __cpuid(r, 0);
    if (r[0] < 7) return false;
    __cpuid(r, 1);
    constexpr int need = 1 << 12 | 1 << 27 | 1 << 28; // FMA, OSXSAVE, AVX
    if ((r[2] & need) != need || (_xgetbv(0) & 6) != 6) return false;
    __cpuidex(r, 7, 0);
    return r[1] & 1 << 5;
#else
    return __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma");
#endif
}
#endif

void traceRows(const float *geo, const float *par, int w, int y0, int y1, uint8_t *out, long long stride)
{
#if defined(OMC_HAS_AVX2)
    static const bool fast = avx2();
    if (fast) return fx_avx2::traceRowsHere(geo, par, w, y0, y1, out, stride);
#endif
    traceRowsHere(geo, par, w, y0, y1, out, stride);
}
int traceRay(const float *geo, const float *par, const float o[3], const float d[3], float &t) { return traceRayHere(geo, par, o, d, t); }
#endif
} // namespace omc::fx
