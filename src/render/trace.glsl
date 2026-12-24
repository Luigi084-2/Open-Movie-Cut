// SPDX-License-Identifier: GPL-3.0-or-later
// Ray tracer for the 3D objects. Compiled twice: as GLSL for the GPU and as C++
// for the processor (see Glsl.h), so both give the same picture.
// The host provides G(i), GI(i): geometry as float / int; P(i), PI(i): parameters
// as float / int; INOUT(type): a parameter passed by reference.
//
// Parameters
//  0 samples  1 fewest samples  2 light set  3 power  4 direction to the light (3)  7 its size
//  8 light colour (3)  11 floor?  12 floor height  13 shadow strength  14 floor reflection
//  15 number of poses  16 finer or coarser textures  17 number of objects
//  28 light set rotation, cos and sin  32 first material  34 size of the largest object
//  35 lens opening  36 sharp distance, 1 = the point looked at  37 surroundings seen?  38 floor colour (3)
//  40 pixel -> view, affine (6)  47 width of a pixel at distance 1
//  48 cameras, one per pose: position, right, up, forward
//  144 objects, one after the other: first node, first triangle, extras of the triangles or -1 (int),
//      materials of the surfaces, 4 axis pointing up in the file, 5 size, 6 scale, 7 textures,
//      8 poses: world -> object, 3 rows of 4
// Material: colour (3), metal, rough, varnish, glass, glow, pattern, its size, 10 holes under, 11 bumps,
//      12 ignores the light?, 13 textures (4), 17 light given off (3)
const int kCam = 48;
const int kInst = 144;
const int kInstSize = 104;
const int kMatSize = 24;
const float kPi = 3.14159265f;

struct Hit { float t; int tri; float u; float v; int inst; };
struct Surf { vec3 p; vec3 n; vec3 g; vec3 coatN; vec3 albedo; float metal; float rough; float coat; float glass; vec3 emit; bool dark; float eps; };

// ---- colour

// Keeps painted colours as they are and only rolls off the brightest part.
vec3 tone(vec3 c) {
    float top = max(c.x, max(c.y, c.z));
    if (top <= 0.76f) return c;
    float d = 0.24f; float peak = 1.0f - d * d / (top + d - 0.76f);
    float g = 1.0f - 1.0f / (0.12f * (top - peak) + 1.0f);
    return mix(c * (peak / top), vec3(peak, peak, peak), g);
}
float encode(float v) { v = clamp(v, 0.0f, 1.0f); return v <= 0.0031308f ? v * 12.92f : 1.055f * pow(v, 1.0f / 2.4f) - 0.055f; }

// ---- noise

float hash1(vec3 p) { p = fract(p * 0.3183099f + vec3(0.71f, 0.113f, 0.419f)); p = p * 17.0f; return fract(p.x * p.y * p.z * (p.x + p.y + p.z)); }
float noise3(vec3 p) {
    vec3 i = floor(p); vec3 f = fract(p);
    f = f * f * (vec3(3.0f, 3.0f, 3.0f) - f * 2.0f);
    float a = mix(mix(hash1(i), hash1(i + vec3(1.0f, 0.0f, 0.0f)), f.x), mix(hash1(i + vec3(0.0f, 1.0f, 0.0f)), hash1(i + vec3(1.0f, 1.0f, 0.0f)), f.x), f.y);
    float b = mix(mix(hash1(i + vec3(0.0f, 0.0f, 1.0f)), hash1(i + vec3(1.0f, 0.0f, 1.0f)), f.x), mix(hash1(i + vec3(0.0f, 1.0f, 1.0f)), hash1(i + vec3(1.0f, 1.0f, 1.0f)), f.x), f.y);
    return mix(a, b, f.z);
}
float fbm(vec3 p) { return noise3(p) * 0.5f + noise3(p * 2.03f) * 0.25f + noise3(p * 4.1f) * 0.125f + noise3(p * 8.2f) * 0.0625f; }
float ign(vec2 p) { return fract(52.9829189f * fract(p.x * 0.06711056f + p.y * 0.00583715f)); }
// Well spread random pairs: a sequence along the samples, shifted per pixel.
vec2 xi(vec2 px, int i, float dim) {
    return fract(vec2(ign(px + vec2(dim * 5.588238f, dim * 2.13f)), ign(px + vec2(47.0f + dim * 3.7f, 17.0f + dim * 5.588238f)))
        + vec2(0.7548776662f, 0.5698402909f) * (float(i) + 1.0f));
}

// ---- surroundings, already blurred for a given roughness

vec3 turned(vec3 d) { return vec3(d.x * P(28) - d.z * P(29), d.y, d.x * P(29) + d.z * P(28)); }
float softBox(vec3 d, vec3 c, vec3 a, vec3 b, float w, float h, float blur) {
    float k = dot(d, c);
    if (k <= 0.02f) return 0.0f;
    float x = abs(dot(d, a)) / k; float y = abs(dot(d, b)) / k;
    float e = blur * 0.5f + 0.02f;
    return (1.0f - smoothstep(w - e, w + e, x)) * (1.0f - smoothstep(h - e, h + e, y)) * (w * h) / ((w + blur * 0.45f) * (h + blur * 0.45f));
}
vec3 env(vec3 dir, float rough) {
    vec3 d = turned(dir);
    int kind = int(P(2));
    float up = d.y * (1.0f - rough * 0.35f);
    float blur = rough * 1.6f;
    vec3 c;
    if (kind == 1) {        // daylight
        vec3 sky = mix(vec3(0.78f, 0.88f, 1.0f), vec3(0.18f, 0.38f, 0.78f), smoothstep(-0.05f, 0.9f, up));
        float cloud = smoothstep(0.42f, 0.75f, fbm(vec3(d.x, d.y * 2.5f, d.z) * 3.0f)) * (1.0f - rough) * smoothstep(0.02f, 0.3f, up);
        sky = mix(sky, vec3(1.15f, 1.15f, 1.17f), cloud * 0.8f);
        vec3 soil = mix(vec3(0.46f, 0.44f, 0.40f), vec3(0.13f, 0.12f, 0.11f), smoothstep(0.0f, 0.75f, -up)); // lighter far away
        c = mix(soil, sky * 1.05f, smoothstep(-0.06f - rough * 0.6f, 0.06f + rough * 0.6f, up));
    } else if (kind == 2) { // sunset
        float sun = max(dot(dir, vec3(P(4), P(5) * 0.3f, P(6))), 0.0f);
        vec3 sky = mix(vec3(1.0f, 0.46f, 0.18f), vec3(0.16f, 0.14f, 0.36f), smoothstep(-0.05f, 0.65f, up));
        sky = sky + vec3(1.6f, 0.62f, 0.18f) * pow(sun, 3.0f + 20.0f * (1.0f - rough));
        c = mix(vec3(0.10f, 0.07f, 0.07f), sky * 0.85f, smoothstep(-0.05f - rough * 0.6f, 0.05f + rough * 0.6f, up));
    } else if (kind == 3) { // neon night
        c = mix(vec3(0.012f, 0.012f, 0.022f), vec3(0.03f, 0.03f, 0.06f), up * 0.5f + 0.5f);
        c = c + vec3(2.7f, 0.22f, 1.6f) * softBox(d, vec3(-0.95f, 0.15f, 0.27f), vec3(0.273f, 0.0f, 0.962f), vec3(0.144f, 0.989f, -0.041f), 0.14f, 1.3f, blur);
        c = c + vec3(0.2f, 2.0f, 2.9f) * softBox(d, vec3(0.93f, 0.2f, 0.31f), vec3(-0.316f, 0.0f, 0.949f), vec3(-0.19f, 0.98f, -0.063f), 0.14f, 1.3f, blur);
        c = c + vec3(1.2f, 0.9f, 3.2f) * softBox(d, vec3(0.0f, 0.94f, -0.342f), vec3(1.0f, 0.0f, 0.0f), vec3(0.0f, 0.342f, 0.94f), 1.2f, 0.12f, blur);
    } else if (kind == 4) { // soft and even
        c = mix(vec3(0.55f, 0.55f, 0.56f), vec3(1.08f, 1.08f, 1.1f), smoothstep(-0.8f, 0.8f, up));
    } else {                // photo studio
        c = mix(vec3(0.16f, 0.16f, 0.17f), vec3(0.30f, 0.31f, 0.33f), smoothstep(-0.7f, 0.7f, up));
        c = c + vec3(3.4f, 3.35f, 3.25f) * softBox(d, vec3(0.0f, 0.966f, 0.259f), vec3(1.0f, 0.0f, 0.0f), vec3(0.0f, -0.259f, 0.966f), 1.0f, 0.55f, blur);
        c = c + vec3(1.7f, 1.74f, 1.85f) * softBox(d, vec3(-0.94f, 0.2f, 0.276f), vec3(0.282f, 0.0f, 0.959f), vec3(0.192f, 0.98f, -0.056f), 0.38f, 0.9f, blur);
        c = c + vec3(1.7f, 1.6f, 1.45f) * softBox(d, vec3(0.9f, 0.1f, 0.424f), vec3(-0.426f, 0.0f, 0.905f), vec3(-0.09f, 0.995f, -0.043f), 0.2f, 1.1f, blur);
        c = c + vec3(1.1f, 1.1f, 1.15f) * softBox(d, vec3(0.0f, 0.25f, -0.968f), vec3(1.0f, 0.0f, 0.0f), vec3(0.0f, 0.968f, 0.25f), 1.4f, 0.12f, blur);
    }
    return c * P(3);
}

// ---- geometry, in the space of the object

vec3 toObject(vec3 p, int inst, int pose, float w) {
    int k = kInst + inst * kInstSize + 8 + pose * 12;
    return vec3(P(k) * p.x + P(k + 1) * p.y + P(k + 2) * p.z + P(k + 3) * w, P(k + 4) * p.x + P(k + 5) * p.y + P(k + 6) * p.z + P(k + 7) * w,
        P(k + 8) * p.x + P(k + 9) * p.y + P(k + 10) * p.z + P(k + 11) * w);
}
vec3 toWorld(vec3 n, int inst, int pose) { // directions only
    int k = kInst + inst * kInstSize + 8 + pose * 12;
    return normalize(vec3(P(k) * n.x + P(k + 4) * n.y + P(k + 8) * n.z, P(k + 1) * n.x + P(k + 5) * n.y + P(k + 9) * n.z, P(k + 2) * n.x + P(k + 6) * n.y + P(k + 10) * n.z));
}
float boxAt(int n, vec3 o, vec3 inv, float limit) {
    float x0 = (G(n) - o.x) * inv.x; float x1 = (G(n + 4) - o.x) * inv.x;
    float y0 = (G(n + 1) - o.y) * inv.y; float y1 = (G(n + 5) - o.y) * inv.y;
    float z0 = (G(n + 2) - o.z) * inv.z; float z1 = (G(n + 6) - o.z) * inv.z;
    float a = max(max(min(x0, x1), min(y0, y1)), max(min(z0, z1), 0.0f));
    float b = min(min(max(x0, x1), max(y0, y1)), min(max(z0, z1), limit));
    return a <= b * 1.0000004f ? a : 1e30f;
}
float away(float d) { return abs(d) > 1e-12f ? 1.0f / d : (d < 0.0f ? -1e12f : 1e12f); }

// ---- textures

vec4 texel(int i) { int c = GI(i); return vec4(float(c & 255), float((c >> 8) & 255), float((c >> 16) & 255), float((c >> 24) & 255)) * (1.0f / 255.0f); }
// tex: where the texture is described; lod: 0 = the picture itself, 1 = half its size…
vec4 textured(int tex, vec2 uv, float lod) {
    int at = PI(tex); int w = int(P(tex + 1)); int h = int(P(tex + 2)); int last = int(P(tex + 3)) - 1;
    int level = int(clamp(lod + 0.5f, 0.0f, float(last)));
    for (int l = 0; l < level; ++l) { at += w * h; w = w > 1 ? w / 2 : 1; h = h > 1 ? h / 2 : 1; }
    float x = fract(uv.x) * float(w) - 0.5f; float y = fract(uv.y) * float(h) - 0.5f;
    float fx_ = floor(x); float fy_ = floor(y);
    int x0 = int(fx_); int y0 = int(fy_);
    int x1 = x0 + 1 >= w ? 0 : x0 + 1; int y1 = y0 + 1 >= h ? 0 : y0 + 1;
    if (x0 < 0) x0 = w - 1;
    if (y0 < 0) y0 = h - 1;
    float a = x - fx_; float b = y - fy_;
    return mix(mix(texel(at + y0 * w + x0), texel(at + y0 * w + x1), a), mix(texel(at + y1 * w + x0), texel(at + y1 * w + x1), a), b);
}
vec3 decoded(vec3 c) { return c * (c * (c * 0.305306011f + vec3(0.682171111f, 0.682171111f, 0.682171111f)) + vec3(0.012522878f, 0.012522878f, 0.012522878f)); }
vec2 placeOf(int extra, float u, float v) {
    return vec2(G(extra), G(extra + 1)) * (1.0f - u - v) + vec2(G(extra + 2), G(extra + 3)) * u + vec2(G(extra + 4), G(extra + 5)) * v;
}
int materialOf(int at, int k) { return int(P(32)) + int(P(int(P(at + 3)) + GI(k + 18))) * kMatSize; }
bool hole(int at, int k, int tri, float u, float v) {
    int extra = PI(at + 2);
    if (extra < 0) return false;
    int m = materialOf(at, k);
    if (P(m + 13) < 0.0f) return false;
    return textured(int(P(at + 7)) + int(P(m + 13)) * 4, placeOf(extra + tri * 12, u, v), 0.0f).w < P(m + 10);
}

// Nearest triangle of one object, or any triangle (for shadows). tri < 0 when nothing is met.
Hit traceOne(int inst, vec3 wo, vec3 wd, int pose, float limit, bool any) {
    vec3 o = toObject(wo, inst, pose, 1.0f); vec3 d = toObject(wd, inst, pose, 0.0f);
    vec3 inv = vec3(away(d.x), away(d.y), away(d.z));
    Hit h; h.t = limit; h.tri = -1; h.u = 0.0f; h.v = 0.0f; h.inst = inst;
    int stack[64];
    int top = 0;
    int at = kInst + inst * kInstSize;
    int nodes = PI(at); int base = PI(at + 1);
    if (boxAt(nodes, o, inv, limit) > 1e29f) return h;
    int node = 0;
    for (int guard = 0; guard < 4096; ++guard) {
        int count = GI(nodes + node * 8 + 7); int first = GI(nodes + node * 8 + 3);
        if (count > 0) {
            for (int i = first; i < first + count; ++i) {
                int k = base + i * 20;
                vec3 e1 = vec3(G(k + 3), G(k + 4), G(k + 5)); vec3 e2 = vec3(G(k + 6), G(k + 7), G(k + 8));
                vec3 q = cross(d, e2);
                float det = dot(e1, q);
                if (abs(det) < 1e-20f) continue;
                float f = 1.0f / det;
                vec3 s = o - vec3(G(k), G(k + 1), G(k + 2));
                float u = f * dot(s, q);
                if (u < -1e-6f || u > 1.000001f) continue;
                vec3 r = cross(s, e1);
                float v = f * dot(d, r);
                if (v < -1e-6f || u + v > 1.000001f) continue;
                float t = f * dot(e2, r);
                if (t > 0.0f && t < h.t && (G(k + 19) < 0.5f || !hole(at, k, i, u, v))) { h.t = t; h.tri = i; h.u = u; h.v = v; if (any) return h; }
            }
        } else {
            float a = boxAt(nodes + first * 8, o, inv, h.t); float b = boxAt(nodes + first * 8 + 8, o, inv, h.t);
            int next = a <= b ? first : first + 1;
            if (min(a, b) < 1e29f) {
                if (max(a, b) < 1e29f && top < 64) { stack[top] = first * 2 + 1 - next; ++top; }
                node = next;
                continue;
            }
        }
        if (top == 0) break;
        --top;
        node = stack[top];
    }
    return h;
}
Hit trace(vec3 wo, vec3 wd, int pose, float limit, bool any) {
    Hit h = traceOne(0, wo, wd, pose, limit, any);
    int count = int(P(17));
    for (int i = 1; i < count; ++i) {
        if (any && h.tri >= 0) break;
        Hit o = traceOne(i, wo, wd, pose, h.t, any);
        if (o.tri >= 0) h = o;
    }
    return h;
}

// ---- materials

void pattern(int kind, float axis, float size, vec3 q, INOUT(vec3) n, INOUT(vec3) albedo, INOUT(float) rough) {
    float f = 1.0f / size;
    if (kind == 1) { // brushed
        float s = noise3(vec3(q.x * 5.0f * f, q.y * 420.0f * f, q.z * 420.0f * f)) - 0.5f;
        n = normalize(n + vec3(0.0f, s * 0.16f, s * 0.16f));
        albedo = albedo * (1.0f + s * 0.16f);
    } else if (kind == 2) { // flakes
        vec3 c = floor(q * (420.0f * f));
        vec3 r = vec3(hash1(c), hash1(c + vec3(7.0f, 1.0f, 3.0f)), hash1(c + vec3(2.0f, 9.0f, 5.0f))) - 0.5f;
        n = normalize(n + r * 0.22f);
        albedo = albedo * (1.0f + r.x * 0.35f);
    } else if (kind == 3) { // wood, the grain runs along the height
        vec3 w = (axis > 1.5f ? vec3(q.z, q.x, q.y) : vec3(q.y, q.z, q.x)) * f;
        float bend = fbm(vec3(w.x * 1.4f, w.y * 3.0f, w.z * 3.0f));
        float ring = length(vec2(w.y + 0.31f, w.z * 0.8f + 0.23f)) * 17.0f + bend * 5.0f;
        float g = fract(ring);
        g = smoothstep(0.0f, 0.75f, g) * (1.0f - smoothstep(0.86f, 1.0f, g));
        float fibre = noise3(vec3(w.x * 9.0f, w.y * 240.0f, w.z * 240.0f));
        albedo = albedo * mix(1.12f, 0.6f, g) * (0.82f + 0.32f * fibre);
        rough = clamp(rough + (fibre - 0.5f) * 0.15f, 0.02f, 1.0f);
    } else if (kind == 4) { // carbon fibre, 2x2 twill
        vec3 a = abs(n);
        vec2 u = a.x > a.y && a.x > a.z ? vec2(q.y, q.z) : (a.y > a.z ? vec2(q.x, q.z) : vec2(q.x, q.y));
        u = u * (46.0f * f);
        vec2 c = floor(u); vec2 r = fract(u);
        bool over = mod(c.x + c.y, 4.0f) < 2.0f;
        float across = over ? r.x : r.y;
        float shine = 0.45f + 1.1f * sin(kPi * across) * (over ? 1.0f : 0.45f);
        albedo = albedo * shine * (0.9f + 0.2f * noise3(vec3(u.x * 9.0f, u.y * 9.0f, 0.0f)));
    } else if (kind == 5) { // marble
        vec3 w = q * (3.2f * f);
        float v = abs(sin((w.x + w.y * 0.6f + w.z * 0.35f) * 3.0f + fbm(w * 1.7f) * 9.0f));
        float vein = pow(1.0f - v, 5.0f) * 0.75f + pow(1.0f - abs(sin(w.y * 5.0f + fbm(w * 3.1f + vec3(5.0f, 1.0f, 2.0f)) * 11.0f)), 9.0f) * 0.35f;
        albedo = mix(albedo * (0.9f + 0.16f * fbm(w * 2.0f)), vec3(0.16f, 0.17f, 0.19f), clamp(vein, 0.0f, 1.0f) * 0.7f);
    } else if (kind == 6) { // grainy
        vec3 w = q * (95.0f * f);
        vec3 r = vec3(noise3(w), noise3(w + vec3(31.0f, 7.0f, 3.0f)), noise3(w + vec3(5.0f, 43.0f, 11.0f))) - 0.5f;
        n = normalize(n + r * 0.5f);
        albedo = albedo * (0.8f + 0.4f * fbm(q * (14.0f * f)));
    } else if (kind == 7) { // layers of a 3D print
        bool z = axis > 1.5f;
        float h = fract((z ? q.z : q.y) * 130.0f * f) - 0.5f;
        vec3 up = z ? vec3(0.0f, 0.0f, 1.0f) : vec3(0.0f, 1.0f, 0.0f);
        float side = 1.0f - abs(dot(n, up));
        n = normalize(n + up * (h * 1.3f * side));
        albedo = albedo * (1.0f - 0.35f * side * smoothstep(0.34f, 0.5f, abs(h)));
    }
}

Surf surfaceAt(Hit h, vec3 wo, vec3 wd, int pose) {
    int at = kInst + h.inst * kInstSize;
    int k = PI(at + 1) + h.tri * 20;
    vec3 e1 = vec3(G(k + 3), G(k + 4), G(k + 5)); vec3 e2 = vec3(G(k + 6), G(k + 7), G(k + 8));
    vec3 q = vec3(G(k), G(k + 1), G(k + 2)) + e1 * h.u + e2 * h.v;
    vec3 n = normalize(vec3(G(k + 9), G(k + 10), G(k + 11)) * (1.0f - h.u - h.v) + vec3(G(k + 12), G(k + 13), G(k + 14)) * h.u + vec3(G(k + 15), G(k + 16), G(k + 17)) * h.v);
    int m = materialOf(at, k);
    Surf s;
    s.albedo = vec3(P(m), P(m + 1), P(m + 2));
    s.metal = P(m + 3); s.rough = P(m + 4); s.coat = P(m + 5); s.glass = P(m + 6); s.dark = P(m + 12) > 0.5f;
    s.emit = vec3(P(m + 17), P(m + 18), P(m + 19));
    s.eps = P(at + 5) * 2e-5f + 1e-6f;
    s.coatN = toWorld(n, h.inst, pose);         // the varnish is smooth, whatever is under it
    int extra = PI(at + 2);
    if (extra >= 0 && P(m + 11) >= 0.0f) {      // a material of the file, not one painted here
        int x = extra + h.tri * 12; int tex = int(P(at + 7));
        vec2 uv = placeOf(x, h.u, h.v);
        vec4 own = texel(x + 6) * (1.0f - h.u - h.v) + texel(x + 7) * h.u + texel(x + 8) * h.v;
        s.albedo = s.albedo * decoded(vec3(own.x, own.y, own.z));
        float wide = G(x + 9) * h.t * P(47) / P(at + 6); // of the texture, seen in one pixel
        if (P(m + 13) >= 0.0f) {
            int t = tex + int(P(m + 13)) * 4;
            vec4 c = textured(t, uv, log2(wide * sqrt(P(t + 1) * P(t + 2)) + 1e-6f) + P(16));
            s.albedo = s.albedo * decoded(vec3(c.x, c.y, c.z));
        }
        if (P(m + 15) >= 0.0f) {
            int t = tex + int(P(m + 15)) * 4;
            vec4 c = textured(t, uv, log2(wide * sqrt(P(t + 1) * P(t + 2)) + 1e-6f) + P(16));
            s.rough = clamp(s.rough * c.y, 0.02f, 1.0f); s.metal = s.metal * c.z;
        }
        if (P(m + 16) >= 0.0f) {
            int t = tex + int(P(m + 16)) * 4;
            vec4 c = textured(t, uv, log2(wide * sqrt(P(t + 1) * P(t + 2)) + 1e-6f) + P(16));
            s.emit = s.emit * decoded(vec3(c.x, c.y, c.z));
        }
        if (P(m + 14) >= 0.0f) {
            float u1 = G(x + 2) - G(x); float v1 = G(x + 3) - G(x + 1); float u2 = G(x + 4) - G(x); float v2 = G(x + 5) - G(x + 1);
            float det = u1 * v2 - u2 * v1;
            vec3 a = (e1 * v2 - e2 * v1) * (det < 0.0f ? -1.0f : 1.0f);
            a = a - n * dot(a, n);
            if (abs(det) > 1e-14f && dot(a, a) > 1e-20f) {
                int t = tex + int(P(m + 14)) * 4;
                vec4 c = textured(t, uv, log2(wide * sqrt(P(t + 1) * P(t + 2)) + 1e-6f) + P(16));
                a = normalize(a);
                vec3 b = cross(n, a) * (det < 0.0f ? 1.0f : -1.0f); // the picture counts downwards
                float nx = (c.x * 2.0f - 1.0f) * P(m + 11); float ny = (c.y * 2.0f - 1.0f) * P(m + 11);
                n = normalize(a * nx + b * ny + n * max(c.z * 2.0f - 1.0f, 0.05f));
            }
        }
    }
    s.emit = s.emit + s.albedo * P(m + 7);
    if (P(m + 8) > 0.5f) pattern(int(P(m + 8)), P(at + 4), P(m + 9), q, n, s.albedo, s.rough);
    s.p = wo + wd * h.t;
    s.g = toWorld(cross(e1, e2), h.inst, pose);
    s.n = toWorld(n, h.inst, pose);
    if (dot(s.g, wd) > 0.0f) s.g = s.g * -1.0f; // files with inside-out triangles look right too
    if (dot(s.n, s.g) < 0.0f) s.n = s.n * -1.0f;
    if (dot(s.coatN, s.g) < 0.0f) s.coatN = s.coatN * -1.0f;
    float back = dot(s.n, wd);                  // a smoothed normal may point away from the eye at the outline
    if (back > -0.02f) s.n = normalize(s.n - wd * (back + 0.02f));
    return s;
}

// ---- light

vec3 tangent(vec3 n) { return abs(n.y) < 0.9f ? normalize(cross(n, vec3(0.0f, 1.0f, 0.0f))) : normalize(cross(n, vec3(1.0f, 0.0f, 0.0f))); }
vec3 around(vec3 axis, vec3 local) { vec3 t = tangent(axis); return t * local.x + cross(axis, t) * local.y + axis * local.z; }
vec3 toLight(vec2 r) {
    float a = r.x * 2.0f * kPi; float q = sqrt(r.y) * P(7);
    return normalize(around(vec3(P(4), P(5), P(6)), vec3(cos(a) * q, sin(a) * q, 1.0f)));
}
vec3 cosine(vec3 n, vec2 r) { float a = r.x * 2.0f * kPi; float q = sqrt(r.y); return around(n, vec3(cos(a) * q, sin(a) * q, sqrt(max(0.0f, 1.0f - r.y)))); }
vec3 ggx(vec3 n, float rough, vec2 r) {
    float a = rough * rough; float y = min(r.y, 0.985f); // the far tail only brings noise
    float c = sqrt((1.0f - y) / (1.0f + (a * a - 1.0f) * y)); float s = sqrt(max(0.0f, 1.0f - c * c)); float p = r.x * 2.0f * kPi;
    return around(n, vec3(cos(p) * s, sin(p) * s, c));
}
float glint(float nh, float nl, float nv, float rough) { // D * G / (4 nl nv)
    float a = max(rough * rough, 0.002f); float a2 = a * a;
    float d = nh * nh * (a2 - 1.0f) + 1.0f;
    float k = a * 0.5f;
    return a2 / (kPi * d * d) / (4.0f * (nl * (1.0f - k) + k) * (nv * (1.0f - k) + k));
}
float bend(float c) { float m = clamp(1.0f - c, 0.0f, 1.0f); float q = m * m; return q * q * m; }
vec3 lightColour() { return vec3(P(8), P(9), P(10)); }

// What a reflection or a bounce sees: one simple evaluation, no further rays.
vec3 simple(Surf s, vec3 d) {
    if (s.dark) return s.emit;
    float nl = max(dot(s.n, vec3(P(4), P(5), P(6))), 0.0f);
    vec3 r = reflect(d, s.n);
    vec3 diffuse = s.albedo * (1.0f - s.metal) * (env(s.n, 1.0f) * 0.7f + lightColour() * (nl * 0.7f));
    return diffuse + env(r, max(s.rough, 0.1f)) * mix(vec3(0.04f, 0.04f, 0.04f), s.albedo, s.metal) + s.emit;
}
vec3 look(vec3 o, vec3 d, int pose, float rough) {
    Hit h = trace(o, d, pose, 1e6f, false);
    if (h.tri < 0) return env(d, rough);
    return simple(surfaceAt(h, o, d, pose), d);
}

vec3 shade(Surf s, vec3 d, vec2 px, int i, int pose) {
    if (s.dark) return s.emit;
    vec3 v = d * -1.0f; vec3 o = s.p + s.g * s.eps;
    float nv = max(dot(s.n, v), 0.02f);
    vec3 f0 = mix(vec3(0.04f, 0.04f, 0.04f), s.albedo, s.metal);
    vec3 base = s.albedo * (1.0f - s.metal) * (1.0f - s.glass);
    vec3 c = s.emit;
    // Main light, with a soft shadow.
    vec3 l = toLight(xi(px, i, 1.0f));
    float nl = dot(s.n, l);
    if (nl > 0.0f && dot(s.g, l) > 0.0f && trace(o, l, pose, 1e6f, true).tri < 0) {
        vec3 h = normalize(l + v);
        float nh = max(dot(s.n, h), 0.0f);
        vec3 f = f0 + (vec3(1.0f, 1.0f, 1.0f) - f0) * bend(max(dot(h, v), 0.0f));
        vec3 k = base + f * min(glint(nh, nl, nv, s.rough) * kPi, 24.0f);
        if (s.coat > 0.0f) k = k + vec3(1.0f, 1.0f, 1.0f) * (s.coat * 0.04f * min(glint(max(dot(s.coatN, h), 0.0f), nl, nv, 0.09f) * kPi, 24.0f));
        c = c + k * lightColour() * nl;
    }
    // Surroundings: one bounce, darkened in the corners.
    vec3 b = cosine(s.n, xi(px, i, 2.0f));
    float open = 1.0f;
    if (base.x + base.y + base.z > 0.003f || s.rough > 0.45f || s.coat > 0.0f) {
        Hit h = trace(o, b, pose, 1e6f, false);
        vec3 in_ = env(s.n, 1.0f);
        if (h.tri >= 0) { in_ = simple(surfaceAt(h, o, b, pose), b) * 0.8f; open = 0.35f; }
        c = c + base * in_;
    }
    vec3 fr = f0 + (max(vec3(1.0f - s.rough, 1.0f - s.rough, 1.0f - s.rough), f0) - f0) * bend(nv);
    if (s.coat > 0.0f || s.rough > 0.45f) c = c + env(reflect(d, s.n), s.rough) * fr * open;
    if (s.coat > 0.0f) {
        vec3 r = reflect(d, s.coatN);
        float under = dot(r, s.g);
        if (under < 0.01f) r = r + s.g * (0.01f - under);
        c = c + look(o, normalize(r), pose, 0.04f) * (s.coat * (0.04f + 0.96f * bend(max(dot(s.coatN, v), 0.02f))));
    }
    else if (s.rough <= 0.45f) {
        vec3 m = s.rough < 0.03f ? s.n : ggx(s.n, s.rough, xi(px, i, 3.0f));
        vec3 r = reflect(d, m);
        if (dot(r, s.g) <= 0.0f) r = reflect(d, s.n);
        if (dot(r, s.g) > 0.0f) c = c + look(o, normalize(r), pose, s.rough) * fr;
    }
    return c;
}

// Colour (premultiplied, linear) seen through one point of the picture.
vec4 seen(vec3 o, vec3 d, vec2 px, int i, int pose) {
    vec3 light = vec3(0.0f, 0.0f, 0.0f); vec3 through = vec3(1.0f, 1.0f, 1.0f);
    vec3 start = o;
    float ground = -1.0f;
    if (P(11) > 0.5f && d.y < -1e-4f && o.y > P(12)) ground = (P(12) - o.y) / d.y;
    for (int n = 0; n < 12; ++n) { // glass lets the ray go on
        Hit h = trace(o, d, pose, 1e6f, false);
        if (h.tri < 0) break;
        Surf s = surfaceAt(h, o, d, pose);
        vec3 c = shade(s, d, px, i, pose);
        light = light + through * c;
        if (s.glass <= 0.0f) return vec4(tone(light), 1.0f);
        float f = 0.04f + 0.96f * bend(max(-dot(s.n, d), 0.0f));
        through = through * mix(vec3(1.0f, 1.0f, 1.0f), s.albedo, 0.55f) * (s.glass * (1.0f - f));
        if (max(through.x, max(through.y, through.z)) < 0.01f) return vec4(tone(light), 1.0f);
        o = s.p - s.g * s.eps;
    }
    // The floor is invisible: only shadows and reflections show on it.
    if (ground > 0.0f) {
        vec3 p = start + d * (ground * 0.99999f);
        float dark = 0.0f;
        vec3 l = toLight(xi(px, i, 4.0f));
        if (l.y > 0.01f && trace(p, l, pose, 1e6f, true).tri >= 0) dark = 0.62f;
        Hit h = trace(p, cosine(vec3(0.0f, 1.0f, 0.0f), xi(px, i, 5.0f)), pose, P(34) * 1.2f, false);
        if (h.tri >= 0) dark = dark + 0.5f * (1.0f - h.t / (P(34) * 1.2f));
        through = through * (1.0f - clamp(dark, 0.0f, 1.0f) * P(13));
        if (P(14) > 0.0f) {
            vec3 m = normalize(vec3(d.x, -d.y, d.z) + (vec3(xi(px, i, 6.0f).x, 0.5f, xi(px, i, 6.0f).y) - 0.5f) * 0.03f);
            Hit r = trace(p, m, pose, 1e6f, false);
            if (r.tri >= 0) {
                float k = P(14) * (0.25f + 0.75f * bend(m.y)) * (1.0f - smoothstep(0.0f, P(34) * 1.1f, r.t));
                light = light + through * simple(surfaceAt(r, p, m, pose), m) * k;
                through = through * (1.0f - k);
            }
        }
    }
    if (P(37) > 0.5f) { // the scene has its own surroundings
        float soft = P(2) < 0.5f || P(2) > 3.5f ? 1.0f : P(2) > 2.5f ? 0.7f : 0.0f; // lamps are not part of the picture
        vec3 back = env(d, soft);
        if (ground > 0.0f) {
            vec3 up = vec3(0.0f, 1.0f, 0.0f);
            vec3 lit = vec3(P(38), P(39), P(46)) * (env(up, 1.0f) * 0.9f + lightColour() * max(P(5), 0.0f));
            vec3 level = normalize(vec3(d.x, 0.004f, d.z));
            back = mix(lit, env(level, soft), smoothstep(5.0f, 45.0f, ground));
        }
        return vec4(tone(light + through * back), 1.0f);
    }
    float a = 1.0f - clamp((through.x + through.y + through.z) / 3.0f, 0.0f, 1.0f);
    return vec4(tone(light), max(a, 0.0f));
}

vec4 pixel(vec2 q) {
    vec4 sum = vec4(0.0f, 0.0f, 0.0f, 0.0f);
    float m = 0.0f; float m2 = 0.0f;
    int most = int(P(0)); int least = int(P(1)); int poses = int(P(15));
    int n = 0;
    for (int i = 0; i < most; ++i) {
        vec2 j = fract(vec2(0.5f, 0.5f) + vec2(0.7548776662f, 0.5698402909f) * float(i)); // same in every pixel: clean outlines
        vec2 e = q + j;
        float x = P(40) * e.x + P(41) * e.y + P(42); float y = P(43) * e.x + P(44) * e.y + P(45);
        int pose = poses > 1 ? int(fract(float(i) * 0.6180339887f + ign(q) * 0.999f) * float(poses)) : 0;
        int k = kCam + pose * 12;
        vec3 eye = vec3(P(k), P(k + 1), P(k + 2)); vec3 right = vec3(P(k + 3), P(k + 4), P(k + 5)); vec3 up = vec3(P(k + 6), P(k + 7), P(k + 8));
        vec3 d = vec3(P(k + 9), P(k + 10), P(k + 11)) + right * x + up * y;
        if (P(35) > 0.0f) { // through the whole lens: only one distance is sharp
            vec2 l = xi(q, i, 7.0f);
            float a = l.x * 2.0f * kPi; float w = sqrt(l.y) * P(35);
            vec3 off = right * (cos(a) * w) + up * (sin(a) * w);
            eye = eye + off; d = d * P(36) - off;
        }
        vec4 c = seen(eye, normalize(d), q, i, pose);
        sum = sum + c;
        float l = c.x * 0.3f + c.y * 0.6f + c.z * 0.1f + c.w * 0.5f;
        m += l; m2 += l * l;
        ++n;
        if (n >= least && mod(float(n), 4.0f) < 0.5f) { // calm enough: no need for more
            float mean = m / float(n);
            float spread = max(m2 / float(n) - mean * mean, 0.0f) / float(n);
            if (spread < 0.000013f) break;
        }
    }
    sum = sum * (1.0f / float(n));
    if (sum.w <= 0.002f && max(sum.x, max(sum.y, sum.z)) <= 0.0005f) return vec4(0.0f, 0.0f, 0.0f, 0.0f);
    // The compositor blends encoded colours, premultiplied.
    float a = clamp(max(sum.w, max(sum.x, max(sum.y, sum.z))), 0.0f, 1.0f);
    return vec4(encode(sum.x / a) * a, encode(sum.y / a) * a, encode(sum.z / a) * a, a);
}
