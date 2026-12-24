// SPDX-License-Identifier: GPL-3.0-or-later
// Every picture effect, written once and compiled twice: as GLSL for Vulkan and
// as C++ (through Glsl.h) for the CPU fallback, so both give the same picture.
// Rules: only .x .y .z .w members, no swizzles, no in/out parameters.
//
// The host provides:
//   vec4 S(vec2 px)              layer picture, bilinear, clamped, premultiplied
//   vec4 sA(vec2 uv), sB(uv)     both sides of a transition, transparent outside
//   vec2 halfPixel()             half an output pixel, in uv
//   float P(int i)               layer parameters
//   vec3 lutAt(int r, int g, int b)     table of the grade
//   vec3 inAt(int r, int g, int b)      table of the source colours, 65 per side
//   vec4 softTexel(int k, int x, int y) small soft copy of the layer: 0 blur, 1 glow

const float PI = 3.14159265;

float luma(vec3 c) { return c.x * 0.2126 + c.y * 0.7152 + c.z * 0.0722; }
float hash1(vec2 p) { vec2 q = fract(p * vec2(0.1031, 0.1130)); float d = dot(q, vec2(q.y + 33.33, q.x + 33.33)); q = q + d; return fract((q.x + q.y) * q.x); }
float noise1(vec2 p) {
    vec2 i = floor(p); vec2 f = fract(p);
    vec2 u = f * f * (vec2(3.0, 3.0) - f * 2.0);
    return mix(mix(hash1(i), hash1(i + vec2(1.0, 0.0)), u.x), mix(hash1(i + vec2(0.0, 1.0)), hash1(i + vec2(1.0, 1.0)), u.x), u.y);
}
float fbm(vec2 p) { return noise1(p) * 0.5 + noise1(p * 2.03 + 17.1) * 0.25 + noise1(p * 4.01 + 5.3) * 0.15 + noise1(p * 8.05 + 9.7) * 0.10; }
vec2 rot2(vec2 v, float a) { float c = cos(a); float s = sin(a); return vec2(v.x * c - v.y * s, v.x * s + v.y * c); }
vec4 over(vec4 a, vec4 b) { return a + b * (1.0 - a.w); }
vec2 mirror(vec2 uv) { vec2 m = mod(uv, vec2(2.0, 2.0)); vec2 h = halfPixel(); return vec2(clamp(1.0 - abs(m.x - 1.0), h.x, 1.0 - h.x), clamp(1.0 - abs(m.y - 1.0), h.y, 1.0 - h.y)); }

// ------------------------------------------------------------------ grading

vec3 lutColor(vec3 c, int n) {
    vec3 p = clamp(c, 0.0, 1.0) * float(n - 1);
    vec3 i = min(floor(p), vec3(float(n - 2), float(n - 2), float(n - 2)));
    vec3 f = p - i;
    int r = int(i.x); int g = int(i.y); int b = int(i.z);
    vec3 x00 = mix(lutAt(r, g, b), lutAt(r + 1, g, b), f.x);
    vec3 x10 = mix(lutAt(r, g + 1, b), lutAt(r + 1, g + 1, b), f.x);
    vec3 x01 = mix(lutAt(r, g, b + 1), lutAt(r + 1, g, b + 1), f.x);
    vec3 x11 = mix(lutAt(r, g + 1, b + 1), lutAt(r + 1, g + 1, b + 1), f.x);
    return mix(mix(x00, x10, f.y), mix(x01, x11, f.y), f.z);
}

vec4 toProject(vec4 c) { // colours of the source -> colours of the project
    if (P(64) < 0.5 || c.w <= 0.0) return c;
    vec3 p = clamp(vec3(c.x, c.y, c.z) / c.w, 0.0, 1.0) * 64.0;
    vec3 i = min(floor(p), vec3(63.0, 63.0, 63.0));
    vec3 f = p - i;
    int r = int(i.x); int g = int(i.y); int b = int(i.z);
    vec3 lo = mix(mix(inAt(r, g, b), inAt(r + 1, g, b), f.x), mix(inAt(r, g + 1, b), inAt(r + 1, g + 1, b), f.x), f.y);
    vec3 hi = mix(mix(inAt(r, g, b + 1), inAt(r + 1, g, b + 1), f.x), mix(inAt(r, g + 1, b + 1), inAt(r + 1, g + 1, b + 1), f.x), f.y);
    return vec4(mix(lo, hi, f.z) * c.w, c.w);
}

float outlineDist(vec2 q, int at, int n) { // distance to an outline of n points, negative inside
    vec2 b = vec2(P(at + n * 2 - 2), P(at + n * 2 - 1));
    float d = 1.0e12; float s = 1.0;
    for (int i = 0; i < n; ++i) {
        vec2 a = vec2(P(at + i * 2), P(at + i * 2 + 1));
        vec2 k = b - a; vec2 w = q - a;
        vec2 r = w - k * clamp(dot(w, k) / max(dot(k, k), 1.0e-6), 0.0, 1.0);
        d = min(d, dot(r, r));
        bool up = q.y >= a.y; bool down = q.y < b.y; bool side = k.x * w.y > k.y * w.x;
        if ((up && down && side) || (!up && !down && !side)) s = -s;
        b = a;
    }
    return s * sqrt(d);
}

float maskAt(vec2 e) { // 1 inside the shape drawn by the user, 0 outside
    vec2 q = rot2(e - vec2(P(66), P(67)), -P(70)); vec2 h = vec2(P(68), P(69));
    vec2 a = abs(q);
    float f = max(P(71), 1.0);
    bool off = q.x < P(76) - f || q.y < P(77) - f || q.x > P(78) + f || q.y > P(79) + f;
    float d = P(65) > 2.5 ? (off ? f : outlineDist(q, 80, int(P(75)))) : P(65) > 1.5 ? (length(a / h) - 1.0) * min(h.x, h.y) : max(a.x - h.x, a.y - h.y);
    float m = 1.0 - smoothstep(-0.5 * f, 0.5 * f, d);
    return P(72) > 0.5 ? 1.0 - m : m;
}

vec3 grade(vec3 c) {
    if (P(25) > 0.5) return lutColor(c, int(P(23))); // already computed into a table (CPU)
    // White balance, at constant brightness
    vec3 wb = vec3(1.0 + 0.35 * P(7), 1.0 - 0.22 * P(8), 1.0 - 0.35 * P(7));
    c = c * (wb / luma(wb)) * pow(2.0, P(1) / 2.2);
    // Blacks and whites: end points
    float lo = -0.15 * P(6); float hi = 1.0 - 0.2 * P(5);
    c = (c - lo) / (hi - lo);
    // Shadows and highlights
    float l = luma(clamp(c, 0.0, 1.0));
    float ws = 1.0 - smoothstep(0.0, 0.6, l); float wh = smoothstep(0.4, 1.0, l);
    c = c + c * (P(4) * ws * 0.9) + P(4) * ws * 0.04;
    c = P(3) > 0.0 ? c + (vec3(1.0, 1.0, 1.0) - c) * (P(3) * wh * 0.6) : c + c * (P(3) * wh * 0.45);
    // Contrast around middle grey
    c = (c - 0.45) * (P(2) > 0.0 ? 1.0 + P(2) : 1.0 + P(2) * 0.8) + 0.45;
    c = clamp(c, 0.0, 1.0);
    // Hue, saturation, vibrance
    if (P(11) != 0.0) {
        float y = c.x * 0.299 + c.y * 0.587 + c.z * 0.114; float i = c.x * 0.596 - c.y * 0.274 - c.z * 0.322; float q = c.x * 0.211 - c.y * 0.523 + c.z * 0.312;
        vec2 iq = rot2(vec2(i, q), P(11));
        c = vec3(y + 0.956 * iq.x + 0.621 * iq.y, y - 0.272 * iq.x - 0.647 * iq.y, y - 1.106 * iq.x + 1.703 * iq.y);
    }
    l = luma(c);
    float sat = max(c.x, max(c.y, c.z)) - min(c.x, min(c.y, c.z));
    float k = P(9) * (1.0 + P(10) * (1.0 - clamp(sat, 0.0, 1.0)));
    c = clamp(vec3(l, l, l) + (c - l) * k, 0.0, 1.0);
    // Lift, gamma, gain wheels, last so that they can tint a black and white picture
    vec3 lift = vec3(P(12), P(13), P(14)); vec3 gam = vec3(P(15), P(16), P(17)); vec3 gain = vec3(P(18), P(19), P(20));
    c = c * gain + lift * (vec3(1.0, 1.0, 1.0) - c);
    c = vec3(pow(max(c.x, 0.0), 1.0 / gam.x), pow(max(c.y, 0.0), 1.0 / gam.y), pow(max(c.z, 0.0), 1.0 / gam.z));
    c = clamp(c, 0.0, 1.0);
    int n = int(P(23));
    if (n > 1) c = mix(c, lutColor(c, n), P(24));
    return c;
}

vec4 softAt(int k, vec2 uv) { // smooth enlargement (quadratic B-spline)
    int w = int(P(479 + k * 3)); int h = int(P(480 + k * 3));
    vec2 q = clamp(uv, 0.0, 1.0) * vec2(float(w), float(h)) - 0.5;
    vec2 i = floor(q + 0.5); vec2 f = q - i;
    vec4 s = vec4(0.0, 0.0, 0.0, 0.0);
    for (int y = 0; y < 3; ++y) for (int x = 0; x < 3; ++x) {
        float a = x == 0 ? 0.5 * (0.5 - f.x) * (0.5 - f.x) : x == 1 ? 0.75 - f.x * f.x : 0.5 * (0.5 + f.x) * (0.5 + f.x);
        float b = y == 0 ? 0.5 * (0.5 - f.y) * (0.5 - f.y) : y == 1 ? 0.75 - f.y * f.y : 0.5 * (0.5 + f.y) * (0.5 + f.y);
        s = s + softTexel(k, clamp(int(i.x) + x - 1, 0, w - 1), clamp(int(i.y) + y - 1, 0, h - 1)) * (a * b);
    }
    return s;
}

vec4 blurred(vec2 e, vec2 size) { // the layer, with its blur
    if (P(473) > 0.5) return softAt(0, e / size);
    if (P(472) <= 0.0) return S(e);
    vec4 s = S(e) * 2.0;
    for (int i = 0; i < 24; ++i) { float t = float(i) * 2.39996; s = s + S(e + vec2(cos(t), sin(t)) * (sqrt((float(i) + 0.5) / 24.0) * P(472))); }
    return s / 26.0;
}

// ------------------------------------------------------------------ mixing

float mixed(int m, float b, float s) { // b: what is below, s: the layer
    if (m == 1) return min(b, s);
    if (m == 2) return b * s;
    if (m == 3) return b >= 1.0 ? 1.0 : s <= 0.0 ? 0.0 : 1.0 - min(1.0, (1.0 - b) / s);
    if (m == 4) return max(0.0, b + s - 1.0);
    if (m == 5) return max(b, s);
    if (m == 6) return b + s - b * s;
    if (m == 7) return b <= 0.0 ? 0.0 : s >= 1.0 ? 1.0 : min(1.0, b / (1.0 - s));
    if (m == 8) return min(1.0, b + s);
    if (m == 9) return b <= 0.5 ? 2.0 * b * s : 1.0 - 2.0 * (1.0 - b) * (1.0 - s);
    if (m == 10) {
        if (s <= 0.5) return b - (1.0 - 2.0 * s) * b * (1.0 - b);
        float d = b <= 0.25 ? ((16.0 * b - 12.0) * b + 4.0) * b : sqrt(b);
        return b + (2.0 * s - 1.0) * (d - b);
    }
    if (m == 11) return s <= 0.5 ? 2.0 * b * s : 1.0 - 2.0 * (1.0 - b) * (1.0 - s);
    if (m == 12) return s < 0.5 ? (s <= 0.0 ? 0.0 : 1.0 - min(1.0, (1.0 - b) / (2.0 * s))) : (s >= 1.0 ? 1.0 : min(1.0, b / (2.0 - 2.0 * s)));
    if (m == 13) return clamp(b + 2.0 * s - 1.0, 0.0, 1.0);
    if (m == 14) return abs(b - s);
    if (m == 15) return b + s - 2.0 * b * s;
    if (m == 16) return max(0.0, b - s);
    if (m == 17) return s <= 0.0 ? (b <= 0.0 ? 0.0 : 1.0) : min(1.0, b / s);
    return s;
}
float lumOf(vec3 c) { return c.x * 0.3 + c.y * 0.59 + c.z * 0.11; }
vec3 withLum(vec3 c, float l) {
    c = c + (l - lumOf(c));
    float n = min(c.x, min(c.y, c.z)); float x = max(c.x, max(c.y, c.z));
    if (n < 0.0) c = (c - l) * (l / max(l - n, 0.00001)) + l;
    if (x > 1.0) c = (c - l) * ((1.0 - l) / max(x - l, 0.00001)) + l;
    return c;
}
float satOf(vec3 c) { return max(c.x, max(c.y, c.z)) - min(c.x, min(c.y, c.z)); }
vec3 withSat(vec3 c, float s) { float n = min(c.x, min(c.y, c.z)); float r = satOf(c); return r > 0.00001 ? (c - n) * (s / r) : vec3(0.0, 0.0, 0.0); }

// Puts a premultiplied colour over another one, with a blend mode.
vec4 blended(int m, vec4 c, vec4 u) {
    if (m == 0 || c.w <= 0.0 || u.w <= 0.0) return c + u * (1.0 - c.w);
    vec3 s = clamp(vec3(c.x, c.y, c.z) / c.w, 0.0, 1.0); vec3 b = clamp(vec3(u.x, u.y, u.z) / u.w, 0.0, 1.0);
    vec3 r = b;
    if (m == 18) r = withLum(withSat(s, satOf(b)), lumOf(b));
    else if (m == 19) r = withLum(withSat(b, satOf(s)), lumOf(b));
    else if (m == 20) r = withLum(s, lumOf(b));
    else if (m == 21) r = withLum(b, lumOf(s));
    else r = vec3(mixed(m, b.x, s.x), mixed(m, b.y, s.y), mixed(m, b.z, s.z));
    r = r * (c.w * u.w);
    return vec4(c.x * (1.0 - u.w) + u.x * (1.0 - c.w) + r.x, c.y * (1.0 - u.w) + u.y * (1.0 - c.w) + r.y, c.z * (1.0 - u.w) + u.z * (1.0 - c.w) + r.z, c.w + u.w - c.w * u.w);
}

// ------------------------------------------------------------------ background removal

float keyKeep(vec4 c) { // 0 background, 1 subject; c in the colours of the project
    if (c.w <= 0.0) return 0.0;
    vec3 u = vec3(c.x, c.y, c.z) / c.w;
    float ly = luma(u); float soft = P(498); float k = 1.0;
    if (P(488) > 1.5) k = 1.0 - smoothstep(1.0 - P(62) - soft, 1.0 - P(62), ly);
    else if (P(488) > 0.5) k = smoothstep(P(62), P(62) + soft, ly);
    else { // distance to the key in chroma, whatever the light
        float back = max(ly + 0.12, 0.2);
        vec2 a = vec2(u.z - ly, u.x - ly) / back; vec2 q = vec2(P(495), P(496));
        k = smoothstep(P(62), P(62) + soft, length(a - q) * 0.5);
    }
    return clamp((k - P(492)) * P(493), 0.0, 1.0);
}

vec2 bent(vec2 e, vec2 size) { // waves and glitches move the place that is read
    if (P(477) > 0.0) e = e + vec2(sin(e.y / size.y * 17.0 + P(487) * 3.0), 0.6 * cos(e.x / size.y * 13.0 + P(487) * 2.0)) * P(477);
    if (P(476) > 0.0) {
        float t = floor(P(27) / 3.0); float k = P(476);
        float band = floor(e.y / size.y * (6.0 + floor(hash1(vec2(t, 3.7)) * 30.0)));
        if (hash1(vec2(band + 11.0, t)) < 0.08 + 0.45 * k) e = e + vec2((hash1(vec2(band, t + 5.0)) - 0.5) * size.x * 0.3 * k, 0.0);
    }
    if (P(475) > 0.0) e = (floor(e / P(475)) + 0.5) * P(475);
    return e;
}

vec4 styled(vec2 e, vec2 size) {
    e = bent(e, size);
    vec4 c = blurred(e, size);
    if (P(475) > 0.0) { float q = P(475) * 0.25; c = (c + blurred(e + vec2(q, q), size) + blurred(e + vec2(-q, q), size) + blurred(e + vec2(q, -q), size) + blurred(e + vec2(-q, -q), size)) / 5.0; }
    if (P(474) > 0.0) { // red outside, blue inside, like a poor lens
        vec2 d = (e / size - 0.5) * P(474);
        vec4 r = blurred(e - d, size); vec4 b = blurred(e + d, size);
        c = vec4(r.x, c.y, b.z, max(c.w, max(r.w, b.w)));
    }
    return c;
}

vec3 halo(vec2 e, vec2 size) { vec4 g = toProject(vec4(0.0, 0.0, 0.0, 1.0) + softAt(1, bent(e, size) / size) * vec4(1.0, 1.0, 1.0, 0.0)); return vec3(g.x, g.y, g.z) * (P(484) * 1.6); }

// Colour of a layer at a position given in source pixels, premultiplied.
vec4 shadeLayer(vec2 e, vec2 size) {
    vec4 c = P(485) > 0.5 ? styled(e, size) : S(e);
    if (P(74) > 0.0 && P(486) < 0.5) { // noise: average of the neighbours that look alike
        float r = max(1.0, size.y / 1080.0);
        vec4 ref = (c * 2.0 + S(e + vec2(r, 0.0)) + S(e - vec2(r, 0.0)) + S(e + vec2(0.0, r)) + S(e - vec2(0.0, r))) / 6.0;
        float limit = 0.012 + 0.09 * P(74) * P(74);
        vec4 sum = ref * 0.5; float total = 0.5;
        vec2 v = vec2(1.0, 0.0);
        for (int i = 0; i < 24; ++i) { // spiral, on whole pixels: no interpolation to pay for
            v = vec2(v.x * -0.737369 - v.y * 0.675490, v.x * 0.675490 + v.y * -0.737369);
            vec4 k = S(e + floor(v * (sqrt((float(i) + 0.5) / 24.0) * r * (2.0 + 5.0 * P(74))) + 0.5));
            vec3 o = vec3(k.x - ref.x, k.y - ref.y, k.z - ref.z) / limit;
            float q = dot(o, o) * 0.4; float w = 1.0 / (1.0 + q * q);
            sum = sum + k * w; total = total + w;
        }
        c = sum / total;
    }
    if (P(22) != 0.0 && P(486) < 0.5) { // sharpen (or soften when negative)
        float r = max(1.0, size.y / 1080.0);
        vec4 around = (S(e + vec2(r, 0.0)) + S(e - vec2(r, 0.0)) + S(e + vec2(0.0, r)) + S(e - vec2(0.0, r))) * 0.25;
        c = clamp(c + (c - around) * (P(22) > 0.0 ? P(22) * 2.0 : P(22)), 0.0, 1.0);
        c = vec4(min(c.x, c.w), min(c.y, c.w), min(c.z, c.w), c.w);
    }
    c = toProject(c);
    if (P(62) > 0.0 && c.w > 0.0) { // green screen
        float keep = keyKeep(c);
        if (P(489) > 0.0) { // softer, tighter or wider outline
            float sum = keep;
            for (int i = 0; i < 20; ++i) { float t = float(i) * 2.39996; sum = sum + keyKeep(toProject(S(e + vec2(cos(t), sin(t)) * (sqrt((float(i) + 0.5) / 20.0) * P(489))))); }
            keep = smoothstep(P(490) - P(491), P(490) + P(491), sum / 21.0);
        }
        if (P(494) > 0.5) return vec4(keep, keep, keep, 1.0) * c.w;
        if (P(488) < 0.5 && P(499) > 0.0 && keep > 0.0) { // colour of the background reflected on the subject: turned to grey
            vec3 u = vec3(c.x, c.y, c.z) / c.w;
            float ly = luma(u); float back = max(ly + 0.12, 0.2);
            vec2 a = vec2(u.z - ly, u.x - ly) / back; vec2 q = vec2(P(495), P(496));
            float tinge = clamp(dot(a, q) / P(497), 0.0, 4.0) * P(499) * (1.0 - smoothstep(P(62) + P(498), P(62) + P(498) + 0.35, length(a - q) * 0.5)) * back / P(497);
            float db = q.x * tinge; float dr = q.y * tinge;
            u = clamp(vec3(u.x - dr, u.y + (0.2126 * dr + 0.0722 * db) / 0.7152, u.z - db), 0.0, 1.0);
            c = vec4(u * c.w, c.w);
        }
        c = c * keep;
    }
    int masks = int(P(28));
    for (int m = 0; m < masks; ++m) { // tracked areas to hide
        int b = 29 + m * 8;
        vec2 center = vec2(P(b + 1), P(b + 2)); vec2 h = vec2(P(b + 3), P(b + 4));
        vec2 q = rot2(e - center, -P(b + 5));
        vec2 a = abs(q) / h;
        float d = P(b + 7) > 0.5 ? length(a) : max(a.x, a.y);
        if (P(b + 7) > 2.5) { // drawn by hand
            if (abs(q.x) > P(464 + m * 2) || abs(q.y) > P(465 + m * 2)) continue;
            d = 1.0 + outlineDist(q, 208 + m * 64, int(P(b + 7))) / min(h.x, h.y);
        }
        float inside = 1.0 - smoothstep(0.94, 1.04, d);
        if (inside <= 0.0) continue;
        vec4 hid = vec4(0.0, 0.0, 0.0, 1.0);
        float amount = P(b + 6);
        if (P(b) < 1.5) { // pixelate: average of each block
            float block = max(2.0, min(h.x, h.y) * mix(0.12, 0.9, amount));
            vec2 o = center + rot2((floor(q / block) + 0.5) * block, P(b + 5));
            hid = vec4(0.0, 0.0, 0.0, 0.0);
            for (int i = 0; i < 16; ++i) hid = hid + S(o + (vec2(float(i % 4), float(i / 4)) - 1.5) * (block * 0.25));
            hid = toProject(hid / 16.0);
        } else if (P(b) < 2.5) { // blur: golden-angle disc
            float radius = min(h.x, h.y) * mix(0.15, 1.1, amount);
            hid = vec4(0.0, 0.0, 0.0, 0.0);
            for (int i = 0; i < 64; ++i) {
                float t = float(i) * 2.39996; float r = sqrt((float(i) + 0.5) / 64.0) * radius;
                hid = hid + S(e + vec2(cos(t), sin(t)) * r);
            }
            hid = toProject(hid / 64.0);
        }
        c = mix(c, hid, inside);
    }
    bool late = c.w < 0.999; // around a title, light spills over what is below
    if (P(484) > 0.0 && !late) { vec3 g = halo(e, size); c = vec4(c.x + g.x * (1.0 - c.x), c.y + g.y * (1.0 - c.y), c.z + g.z * (1.0 - c.z), c.w); }
    if (P(485) > 0.5 && P(65) > 0.5 && P(73) > 0.5) c = mix(toProject(S(e)), c, maskAt(e));
    if (P(0) > 0.5 && c.w > 0.0) {
        vec3 u = vec3(c.x, c.y, c.z) / c.w;
        vec3 g = grade(u);
        vec2 v = e / size - 0.5;
        if (P(21) != 0.0) { float f = smoothstep(0.25, 0.85, length(v) * 1.25) * P(21); g = P(21) > 0.0 ? g * (1.0 - f) : mix(g, vec3(1.0, 1.0, 1.0), -f); }
        if (P(26) > 0.0) { float k = max(1.0, size.y / 1080.0); g = clamp(g + (hash1(floor(e / k) + P(27) * 7.13) - 0.5) * P(26) * 0.35, 0.0, 1.0); }
        if (P(65) > 0.5 && P(73) > 0.5) g = mix(u, g, maskAt(e));
        c = vec4(g.x * c.w, g.y * c.w, g.z * c.w, c.w);
    }
    if (P(65) > 0.5 && P(73) < 0.5) c = c * maskAt(e);
    if (P(484) > 0.0 && late) { vec3 g = halo(e, size); c = vec4(min(1.0, c.x + g.x), min(1.0, c.y + g.y), min(1.0, c.z + g.z), c.w); }
    return c;
}

// ------------------------------------------------------------------ transitions

float shapeDist(int shape, vec2 q) { // 0 at the centre, grows outwards
    if (shape == 1) return (abs(q.x) + abs(q.y)) * 0.75;
    if (shape == 2) return max(abs(q.x), abs(q.y));
    if (shape == 3) { float a = atan(q.x, -q.y); float k = abs(fract(a * 5.0 / (2.0 * PI) + 0.5) - 0.5) * 2.0; return length(q) * mix(0.75, 1.75, k); }
    if (shape == 4) { vec2 h = vec2(abs(q.x), -q.y + 0.18); float d = length(vec2(h.x, h.y - sqrt(h.x) * 0.55)); return d * 0.95; }
    if (shape == 5) { vec2 h = abs(q); return max(h.x * 0.866 + h.y * 0.5, h.y); }
    return length(q);
}

vec4 blurA(vec2 uv, float r, float asp) { vec4 s = vec4(0.0, 0.0, 0.0, 0.0); for (int i = 0; i < 24; ++i) { float t = float(i) * 2.39996; float d = sqrt((float(i) + 0.5) / 24.0) * r; s = s + sA(mirror(uv + vec2(cos(t) * d / asp, sin(t) * d))); } return s / 24.0; }
vec4 blurB(vec2 uv, float r, float asp) { vec4 s = vec4(0.0, 0.0, 0.0, 0.0); for (int i = 0; i < 24; ++i) { float t = float(i) * 2.39996; float d = sqrt((float(i) + 0.5) / 24.0) * r; s = s + sB(mirror(uv + vec2(cos(t) * d / asp, sin(t) * d))); } return s / 24.0; }

// p goes from 0 (only A) to 1 (only B). dir holds a direction or options.
vec4 transition(int type, float p, vec2 uv, vec2 dir, float asp) {
    vec2 c = uv - 0.5;
    vec2 q = vec2(c.x * asp, c.y) * 2.0;              // square units, 1 = half height
    float corner = length(vec2(asp, 1.0));
    float e = p * p * (3.0 - 2.0 * p);
    float mid = 1.0 - abs(2.0 * p - 1.0);              // 0 at both ends, 1 half way
    vec4 none = vec4(0.0, 0.0, 0.0, 0.0);

    if (type >= 90) { // not a transition: B cuts A out, by its alpha (90, 91) or its light (92, 93)
        vec4 m = sB(uv); float k = type < 92 ? m.w : luma(vec3(m.x, m.y, m.z));
        return sA(uv) * clamp(type == 91 || type == 93 ? 1.0 - k : k, 0.0, 1.0);
    }
    if (type == 0) return mix(sA(uv), sB(uv), p);
    if (type == 1) { vec4 k = vec4(dir.x, dir.x, dir.x, 1.0); return p < 0.5 ? mix(sA(uv), k, p * 2.0) : mix(k, sB(uv), p * 2.0 - 1.0); }
    if (type == 2) return clamp(sA(uv) * min(1.0, 2.0 - 2.0 * p) + sB(uv) * min(1.0, 2.0 * p), 0.0, 1.0);
    if (type == 3) { vec4 a = sA(uv); float l = luma(vec3(a.x, a.y, a.z)); l = dir.x > 0.0 ? 1.0 - l : l; return mix(a, sB(uv), 1.0 - smoothstep(p * 1.3 - 0.3, p * 1.3, l)); }
    if (type == 4 || type == 5) { // straight and soft wipes
        float w = type == 4 ? 0.004 : 0.3;
        float t = dot(c, dir) / (abs(dir.x) + abs(dir.y)) + 0.5;
        return mix(sB(uv), sA(uv), smoothstep(0.0, w, t - p * (1.0 + w) + w));
    }
    if (type == 6 || type == 7) { float t = abs(dot(c, dir)) * 2.0; t = type == 7 ? 1.0 - t : t; return mix(sB(uv), sA(uv), smoothstep(0.0, 0.01, t - p * 1.01 + 0.01)); }
    if (type == 8) { // iris; dir.x = shape, dir.y = 1 to close
        int shape = int(dir.x);
        float m = shape == 1 ? (asp + 1.0) * 0.75 : shape == 2 ? max(asp, 1.0) : shape == 3 ? corner * 1.75 : shape == 4 ? corner * 1.3 : corner;
        float t = shapeDist(shape, q) / m;
        float r = dir.y > 0.5 ? 1.0 - e : e;
        float k = smoothstep(0.0, 0.01, t - r * 1.01 + 0.01);
        return dir.y > 0.5 ? mix(sA(uv), sB(uv), k) : mix(sB(uv), sA(uv), k);
    }
    if (type == 9) { // clock; dir.x = direction, dir.y = number of hands
        float t = fract(atan(q.x * dir.x, -q.y) / (2.0 * PI) * dir.y);
        return mix(sB(uv), sA(uv), smoothstep(0.0, 0.006, t - p * 1.006 + 0.006));
    }
    if (type == 10) { float t = fract(dot(vec2(c.x * asp, c.y), dir) * 7.0 + 0.5); return mix(sB(uv), sA(uv), smoothstep(0.0, 0.04, t - p * 1.04 + 0.04)); }
    if (type == 11) { // checkerboard
        vec2 g = vec2(uv.x * floor(8.0 * asp + 0.5), uv.y * 8.0) + 0.0007; vec2 i = floor(g);
        float odd = mod(i.x + i.y, 2.0); float t = clamp(p * 2.0 - odd, 0.0, 1.0);
        return mix(sB(uv), sA(uv), smoothstep(0.0, 0.04, fract(g.x) - t * 1.04 + 0.04));
    }
    if (type == 12) { vec2 i = floor(vec2(uv.x * floor(dir.x * asp + 0.5), uv.y * dir.x)); float r = hash1(i + 3.0); return mix(sB(uv), sA(uv), smoothstep(0.0, 0.12, r * 0.999 - p * 1.12 + 0.12)); }
    if (type == 13) { vec2 b = uv + dir * (1.0 - e); return over(sB(b), sA(uv)); }
    if (type == 14) return over(sB(uv + dir * (1.0 - e)), sA(uv - dir * e));
    if (type == 15) return over(sA(uv - dir * e), sB(uv));
    if (type == 16) { float s = dot(c, dir) < 0.0 ? -1.0 : 1.0; vec2 a = uv - dir * (s * e * 0.5); return dot(a - 0.5, dir) * s < 0.0 ? sB(uv) : over(sA(a), sB(uv)); }
    if (type == 17) { vec4 a = sA(c / (1.0 + e * 1.5) + 0.5); vec4 b = sB(c / (0.7 + 0.3 * e) + 0.5); return mix(a, over(b, a), smoothstep(0.35, 0.8, p)); }
    if (type == 18) { vec4 a = sA(c / max(0.02, 1.0 - e) + 0.5); return over(a * (1.0 - smoothstep(0.7, 1.0, p)), sB(c / (1.6 - 0.6 * e) + 0.5)); }
    if (type == 19 || type == 20) { // blurred zoom / spin
        vec4 s = none; float amount = mid * (type == 19 ? 0.6 : 0.5);
        for (int i = 0; i < 20; ++i) {
            float t = (float(i) + hash1(uv * 913.0)) / 20.0 * amount;
            vec2 v;
            if (type == 19) v = c * (1.0 - t) / (1.0 + e * 0.8 - step(0.5, p) * 0.8) + 0.5;
            else { vec2 r = rot2(vec2(c.x * asp, c.y), (e - step(0.5, p)) * 2.5 * dir.x + t); v = vec2(r.x / asp, r.y) + 0.5; }
            s = s + (p < 0.5 ? sA(mirror(v)) : sB(mirror(v)));
        }
        return s / 20.0;
    }
    if (type == 21) { // whip pan
        vec4 s = none; float k = p < 0.5 ? 8.0 * p * p * p * p : 1.0 - 8.0 * pow(1.0 - p, 4.0);
        float smear = mid * mid * 0.35;
        for (int i = 0; i < 24; ++i) {
            vec2 v = uv - dir * (k + (float(i) / 23.0 - 0.5) * smear);
            float side = dot(v, dir) - (dir.x + dir.y < 0.0 ? -1.0 : 0.0);
            s = s + (side >= 0.0 ? sA(mirror(v)) : sB(mirror(v + dir)));
        }
        return s / 24.0;
    }
    if (type == 22) { float r = mid * 0.12; return mix(blurA(uv, r, asp), blurB(uv, r, asp), smoothstep(0.3, 0.7, p)); }
    if (type == 23) { float n = mix(400.0, 12.0, pow(mid, 0.35)); vec2 g = vec2(n * asp, n); vec2 v = mid < 0.02 ? uv : (floor(uv * g) + 0.5) / g; return mix(sA(v), sB(v), smoothstep(0.4, 0.6, p)); }
    if (type == 24) { // digital glitch
        float t = floor(p * 14.0); float row = floor(uv.y * 24.0 + 0.0007);
        float h = hash1(vec2(row, t)); float s = step(1.0 - mid * 0.8, h) * (hash1(vec2(t, row + 5.0)) - 0.5) * 0.5 * mid;
        float k = step(hash1(vec2(row * 0.5, t + 9.0)), smoothstep(0.2, 0.8, p)); float sp = 0.03 * mid;
        vec2 v = uv + vec2(s, 0.0);
        vec4 r = mix(sA(mirror(v + vec2(sp, 0.0))), sB(mirror(v + vec2(sp, 0.0))), k); vec4 g = mix(sA(mirror(v)), sB(mirror(v)), k); vec4 b = mix(sA(mirror(v - vec2(sp, 0.0))), sB(mirror(v - vec2(sp, 0.0))), k);
        return vec4(r.x, g.y, b.z, max(r.w, max(g.w, b.w)));
    }
    if (type == 25) { float s = mid * 0.06; vec4 r = mix(sA(mirror(uv + vec2(s, 0.0))), sB(mirror(uv + vec2(s, 0.0))), p); vec4 g = mix(sA(uv), sB(uv), p); vec4 b = mix(sA(mirror(uv - vec2(s, 0.0))), sB(mirror(uv - vec2(s, 0.0))), p); return vec4(r.x, g.y, b.z, g.w); }
    if (type == 26) { // light leak
        float n = fbm(vec2(uv.x * 2.0 * asp - p * 3.0, uv.y * 1.5 + p)); float g = smoothstep(0.75 - mid * 0.75, 1.1 - mid * 0.5, n + (1.0 - uv.x) * 0.25) * mid * 1.6;
        vec4 k = mix(sA(uv), sB(uv), smoothstep(0.35, 0.65, p + (n - 0.5) * 0.4));
        return vec4(min(1.0, k.x + g), min(1.0, k.y + g * g * 0.6), min(1.0, k.z + g * g * g * 0.25), max(k.w, min(1.0, g)));
    }
    if (type == 27) { float f = pow(mid, 3.0); vec4 k = p < 0.5 ? sA(uv) : sB(uv); return mix(k * (1.0 + f), vec4(1.0, 1.0, 1.0, 1.0), f) * vec4(1.0, 1.0, 1.0, 1.0); }
    if (type == 28) { float d = length(q); vec2 o = (d > 0.001 ? q / d : q) * (sin(d * 14.0 - p * 18.0) * 0.045 * mid); vec2 v = mirror(uv + vec2(o.x / asp, o.y)); return mix(sA(v), sB(v), smoothstep(0.25, 0.75, p)); }
    if (type == 29) { float d = length(q); float a = mid * mid * 5.0 * dir.x * max(0.0, 1.0 - d / corner); vec2 r = rot2(vec2(c.x * asp, c.y), a); vec2 v = mirror(vec2(r.x / asp, r.y) + 0.5); return mix(sA(v), sB(v), smoothstep(0.35, 0.65, p)); }
    if (type == 30) { vec2 v = mirror(uv + vec2(sin(uv.y * 18.0 + p * 10.0), sin(uv.x * 14.0 + p * 8.0) * 0.6) * (0.06 * mid)); return mix(sA(v), sB(v), smoothstep(0.25, 0.75, p)); }
    if (type == 31) { // ink (dir.x = 0) or burning paper (dir.x = 1)
        float n = fbm(vec2(uv.x * asp, uv.y) * (dir.x > 0.5 ? 5.0 : 3.0) + 2.7); float t = (n - 0.2) / 0.6 - (p * 1.3 - 0.15);
        vec4 k = mix(sB(uv), sA(uv), smoothstep(-0.02, dir.x > 0.5 ? 0.0 : 0.08, t));
        if (dir.x > 0.5) { float f = (1.0 - smoothstep(0.0, 0.10, abs(t))) * min(1.0, mid * 6.0); float d = smoothstep(0.0, 0.16, t); if (t > 0.0) k = mix(k * vec4(d, d, d, 1.0), k, 1.0 - min(1.0, mid * 6.0)); k = vec4(min(1.0, k.x + f), min(1.0, k.y + f * f * 0.65), min(1.0, k.z + f * f * f * 0.3), max(k.w, f)); }
        return k;
    }
    if (type == 32) { // rotating cube
        float a = e * PI * 0.5; vec4 bg = vec4(0.0, 0.0, 0.0, 1.0) * min(1.0, mid * 8.0);
        float along = dot(c, dir); vec2 perp = vec2(abs(dir.y), abs(dir.x)); float across = dot(c, perp);
        vec4 best = none; float z = 1e9;
        for (int f = 0; f < 2; ++f) {
            float an = a - float(f) * PI * 0.5;      // face normal direction
            float ca = cos(an); float sa = sin(an);  // face centre: (-sa, 1-ca)/2, seen from distance 2
            float den = ca * 2.0 - along * sa; if (ca <= 0.001 || abs(den) < 0.0001) continue;
            float eye = 2.0; float u = (along * (eye + 0.5 - 0.5 * ca) + eye * 0.5 * sa) / (eye * ca - along * sa);
            float depth = 0.5 - 0.5 * ca + u * sa; float w = across * (eye + depth) / eye;
            if (abs(u) > 0.5 || abs(w) > 0.5 || depth > z) continue;
            vec2 v = dir * u + perp * w + 0.5; float sh = 0.45 + 0.55 * ca;
            best = (f == 0 ? sA(v) : sB(v)) * vec4(sh, sh, sh, 1.0); z = depth;
        }
        return over(best, bg);
    }
    if (type == 33) { // card flip
        float a = e * PI; float ca = cos(a); float sa = sin(a); float along = dot(c, dir); vec2 perp = vec2(abs(dir.y), abs(dir.x)); float across = dot(c, perp);
        float eye = 2.2; float den = eye * ca - along * sa; vec4 bg = vec4(0.0, 0.0, 0.0, 1.0) * min(1.0, mid * 8.0);
        if (abs(den) < 0.0005) return bg;
        float u = along * eye / den; float dz = u * sa; float w = across * (eye + dz) / eye;
        if (abs(u) > 0.5 || abs(w) > 0.5) return bg;
        float sh = 0.5 + 0.5 * abs(ca);
        return over((ca > 0.0 ? sA(dir * u + perp * w + 0.5) : sB(dir * (-u) + perp * w + 0.5)) * vec4(sh, sh, sh, 1.0), bg);
    }
    if (type == 34) { // page turn: the page rolls over a moving cylinder
        vec2 n = normalize(vec2(dir.x * asp, dir.y)); vec2 s = vec2(c.x * asp, c.y); float ext = (abs(n.x) * asp + abs(n.y)) * 0.5;
        float r = 0.09; float pos = mix(-ext, ext + r * 4.0, e) ; float d = -dot(s, n); float line = -pos; float x = d - line; // x < 0: flat page
        vec4 b = sB(uv);
        if (x > r) { float sh = 1.0 - 0.45 * (1.0 - smoothstep(0.0, 0.16, x - r)) * min(1.0, mid * 5.0); return b * vec4(sh, sh, sh, 1.0); }
        vec4 res = b;
        if (x > 0.0) { float th = asin(clamp(x / r, 0.0, 1.0)); vec2 v = s - n * (r * th - x); vec4 front = sA(vec2(v.x / asp, v.y) + 0.5); float l = 1.0 - 0.35 * x / r; res = over(front * vec4(l, l, l, 1.0), b); }
        else res = over(sA(uv), b);
        float th2 = PI - asin(clamp(x / r, -1.0, 1.0)); float back = x > 0.0 ? r * th2 : r * PI - x; // underside, seen from above
        vec2 v2 = s - n * (back - x); vec4 un = sA(vec2(v2.x / asp, v2.y) + 0.5);
        if (un.w > 0.0) { float l = x > 0.0 ? 0.95 - 0.3 * x / r : 0.95; vec3 paper = mix(vec3(un.x, un.y, un.z), vec3(un.w, un.w, un.w), 0.72) * l; res = over(vec4(paper.x, paper.y, paper.z, un.w), res); }
        return res;
    }
    if (type == 35) { // old television
        float t = p < 0.5 ? p * 2.0 : 2.0 - p * 2.0; float h = max(0.014, 1.0 - smoothstep(0.0, 0.8, t)); float w = max(0.003, 1.0 - smoothstep(0.65, 1.0, t));
        vec2 v = vec2(c.x / w, c.y / h) + 0.5; vec4 k = p < 0.5 ? sA(v) : sB(v); float g = smoothstep(0.3, 1.0, t) * 0.8;
        return over(k + (vec4(1.0, 1.0, 1.0, 1.0) - k) * (g * k.w), vec4(0.0, 0.0, 0.0, 1.0) * min(1.0, t * 12.0));
    }
    if (type == 36) { vec2 v = uv; float t = max(0.001, 1.0 - e); if (dir.x != 0.0) v = vec2(dir.x > 0.0 ? 1.0 - (1.0 - uv.x) / t : uv.x / t, uv.y); else v = vec2(uv.x, dir.y > 0.0 ? 1.0 - (1.0 - uv.y) / t : uv.y / t); return over(sA(v), sB(uv)); }
    if (type == 37) { float d = length(q) * 0.5; float a = atan(q.y, q.x) + p * 3.0; float n = PI / 3.0; a = abs(mod(a, n * 2.0) - n); vec2 k = vec2(cos(a) * d / asp, sin(a) * d) + 0.5; vec2 v = mirror(mix(uv, k, smoothstep(0.0, 0.35, mid))); return mix(sA(v), sB(v), smoothstep(0.4, 0.6, p)); }
    if (type == 38) { // honeycomb
        vec2 g = vec2(uv.x * asp, uv.y) * 9.0; vec2 r = vec2(1.0, 1.7320508); vec2 h = r * 0.5; vec2 a = mod(g, r) - h; vec2 b = mod(g - h, r) - h;
        vec2 l = dot(a, a) < dot(b, b) ? a : b; vec2 id = g - l; float t = clamp(p * 2.0 - (id.x / 9.0 / asp * 0.5 + hash1(floor(id * 2.0 + 0.5)) * 0.5), 0.0, 1.0);
        vec2 m = abs(l); float d = max(m.x, m.x * 0.5 + m.y * 0.866) * 2.0;
        return mix(sB(uv), sA(uv), smoothstep(0.0, 0.05, d - t * 1.05));
    }
    if (type == 39) { float n = floor(dot(uv, vec2(abs(dir.y), abs(dir.x))) * 8.0 + 0.0007); float s = mod(n, 2.0) < 0.5 ? 1.0 : -1.0; return over(sA(uv - dir * (s * e)), sB(uv)); }
    if (type == 40) { float t = p < 0.55 ? 1.0 - pow(p / 0.55, 2.0) : p < 0.82 ? 0.14 * (1.0 - pow((p - 0.685) / 0.135, 2.0)) : 0.04 * (1.0 - pow((p - 0.91) / 0.09, 2.0)); return over(sB(uv + dir * max(0.0, t)), sA(uv)); }
    if (type == 41) { vec2 g = vec2(uv.x * asp, uv.y) * 22.0; float d = length(fract(g) - 0.5); float t = clamp(p * 2.0 - uv.x, 0.0, 1.0); return mix(sB(uv), sA(uv), smoothstep(0.0, 0.06, d - t * 0.78)); }
    if (type == 42) { // fly through
        float z = p < 0.5 ? 1.0 + pow(p * 2.0, 3.0) * 7.0 : 1.0 / (1.0 + pow(2.0 - p * 2.0, 3.0) * 1.5);
        vec2 v = mirror(c / z + 0.5); return mix(sA(v), sB(v), smoothstep(0.42, 0.58, p));
    }
    if (type == 43) { float t = floor(p * 24.0); vec2 o = (vec2(hash1(vec2(t, 1.0)), hash1(vec2(t, 2.0))) - 0.5) * (0.12 * mid); float z = 1.0 - 0.1 * mid; vec2 v = mirror(rot2(c, (hash1(vec2(t, 3.0)) - 0.5) * 0.15 * mid) * z + 0.5 + o); return mix(sA(v), sB(v), smoothstep(0.4, 0.6, p)); }
    if (type == 44) { // film roll: several frames race past
        float k = e * 4.0; vec2 v = uv + vec2(0.0, k); float n = floor(v.y); vec2 f = vec2(v.x, fract(v.y)); vec4 s = none; float sm = mid * 0.25;
        for (int i = 0; i < 12; ++i) { float y = v.y + (float(i) / 11.0 - 0.5) * sm; float m = floor(y); vec2 g = vec2(f.x, y - m); s = s + (m < 0.5 ? sA(g) : m > 3.5 ? sB(g) : mod(m, 2.0) < 0.5 ? sA(g) : sB(g)); }
        return n >= 4.0 && mid < 0.001 ? sB(uv) : s / 12.0;
    }
    if (type == 45) { // spiral of tiles
        vec2 i = floor(vec2(uv.x * 9.0, uv.y * 9.0)) - 4.0; float ring = max(abs(i.x), abs(i.y)); float a = atan(i.y, i.x) / (2.0 * PI) + 0.5;
        float t = (ring + a) / 5.0; t = dir.x > 0.0 ? 1.0 - t : t; return mix(sB(uv), sA(uv), smoothstep(0.0, 0.06, t * 0.999 - p * 1.06 + 0.06));
    }
    return mix(sA(uv), sB(uv), step(0.5, p));
}
