// SPDX-License-Identifier: GPL-3.0-or-later
// Just enough of GLSL in C++ to compile effects.glsl for the CPU.
#pragma once
#include <cmath>

namespace omc::fx {
struct vec2 { float x = 0, y = 0; vec2() = default; vec2(float a, float b) : x(a), y(b) {} };
struct vec3 { float x = 0, y = 0, z = 0; vec3() = default; vec3(float a, float b, float c) : x(a), y(b), z(c) {} };
struct vec4 { float x = 0, y = 0, z = 0, w = 0; vec4() = default; vec4(vec3 a, float b) : x(a.x), y(a.y), z(a.z), w(b) {} vec4(float a, float b, float c, float d) : x(a), y(b), z(c), w(d) {} };
#define OMC_OP(o) \
    inline vec2 operator o(vec2 a, vec2 b) { return {a.x o b.x, a.y o b.y}; } inline vec2 operator o(vec2 a, float b) { return a o vec2(b, b); } inline vec2 operator o(float a, vec2 b) { return vec2(a, a) o b; } \
    inline vec3 operator o(vec3 a, vec3 b) { return {a.x o b.x, a.y o b.y, a.z o b.z}; } inline vec3 operator o(vec3 a, float b) { return a o vec3(b, b, b); } inline vec3 operator o(float a, vec3 b) { return vec3(a, a, a) o b; } \
    inline vec4 operator o(vec4 a, vec4 b) { return {a.x o b.x, a.y o b.y, a.z o b.z, a.w o b.w}; } inline vec4 operator o(vec4 a, float b) { return a o vec4(b, b, b, b); } inline vec4 operator o(float a, vec4 b) { return vec4(a, a, a, a) o b; }
OMC_OP(+) OMC_OP(-) OMC_OP(*) OMC_OP(/)
#undef OMC_OP
#define OMC_F1(n) inline float n(float a) { return std::n(a); }
OMC_F1(sin) OMC_F1(cos) OMC_F1(asin) OMC_F1(sqrt) OMC_F1(floor) OMC_F1(abs)
#undef OMC_F1
inline float log2(float a) { return std::log2(a); }
inline float atan(float y, float x) { return std::atan2(y, x); }
inline float pow(float a, float b) { return std::pow(a, b); }
inline float min(float a, float b) { return a < b ? a : b; }
inline float max(float a, float b) { return a > b ? a : b; }
inline float fract(float a) { return a - std::floor(a); }
inline float mod(float a, float b) { return a - b * std::floor(a / b); }
inline float step(float e, float x) { return x < e ? 0.f : 1.f; }
inline float clamp(float v, float a, float b) { return min(max(v, a), b); }
inline float mix(float a, float b, float t) { return a * (1.f - t) + b * t; }
inline float smoothstep(float a, float b, float x) { const float t = clamp((x - a) / (b - a), 0, 1); return t * t * (3.f - 2.f * t); }
inline vec2 floor(vec2 a) { return {floor(a.x), floor(a.y)}; }
inline vec3 floor(vec3 a) { return {floor(a.x), floor(a.y), floor(a.z)}; }
inline vec2 fract(vec2 a) { return {fract(a.x), fract(a.y)}; }
inline vec2 abs(vec2 a) { return {abs(a.x), abs(a.y)}; }
inline vec2 mod(vec2 a, vec2 b) { return {mod(a.x, b.x), mod(a.y, b.y)}; }
inline vec3 min(vec3 a, vec3 b) { return {min(a.x, b.x), min(a.y, b.y), min(a.z, b.z)}; }
inline vec2 clamp(vec2 v, float a, float b) { return {clamp(v.x, a, b), clamp(v.y, a, b)}; }
inline vec3 clamp(vec3 v, float a, float b) { return {clamp(v.x, a, b), clamp(v.y, a, b), clamp(v.z, a, b)}; }
inline vec4 clamp(vec4 v, float a, float b) { return {clamp(v.x, a, b), clamp(v.y, a, b), clamp(v.z, a, b), clamp(v.w, a, b)}; }
inline vec2 mix(vec2 a, vec2 b, float t) { return a * (1.f - t) + b * t; }
inline vec3 mix(vec3 a, vec3 b, float t) { return a * (1.f - t) + b * t; }
inline vec4 mix(vec4 a, vec4 b, float t) { return a * (1.f - t) + b * t; }
inline float dot(vec2 a, vec2 b) { return a.x * b.x + a.y * b.y; }
inline float length(vec2 a) { return std::sqrt(dot(a, a)); }
inline vec2 normalize(vec2 a) { return a / length(a); }
inline vec3 fract(vec3 a) { return {fract(a.x), fract(a.y), fract(a.z)}; }
inline vec3 abs(vec3 a) { return {abs(a.x), abs(a.y), abs(a.z)}; }
inline vec3 max(vec3 a, vec3 b) { return {max(a.x, b.x), max(a.y, b.y), max(a.z, b.z)}; }
inline float dot(vec3 a, vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline float length(vec3 a) { return std::sqrt(dot(a, a)); }
inline vec3 normalize(vec3 a) { return a / length(a); }
inline vec3 cross(vec3 a, vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline vec3 reflect(vec3 d, vec3 n) { return d - n * (2.f * dot(n, d)); }
} // namespace omc::fx
