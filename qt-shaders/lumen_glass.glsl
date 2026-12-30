// LumenGlass | shared body of the Qt Quick shaders. Not a shader by itself:
// lumen_*.frag set LG_PASS and include it, compile.sh inlines it on install.
// Canonical Kube (kube.io/blog/liquid-glass-css-svg/) convex squircle dome +
// finite slab glassThickness Snell refraction + Apple iOS 26 crystal specular rim.
//
//   LG_PASS=1  internal backdrop: quartic/circular SDF, convex squircle Snell ray,
//              1 or 3 taps (physical RGB dispersion when LG_CHROMA=1)
//           2  procedural overlay, no sampler
//           3  branchless union of LG_COUNT=2/3/4 capsules, one achromatic tap
//              (none with LG_MORPH_OVERLAY=1)
// LG_LINEAR=0 (default) reads and writes encoded sRGB, the Qt Quick convention:
//           one decode after each tap, one encode before premultiplication.
// LG_CHROMA=0 removes dispersion at compile time. OpenGL ES never has it.
// LG_POWER=4 (default) quartic corners, or 2 circular.
// LG_CONTOUR=0 handles every radius. 1 only for r+bevel+2 <= minHalf, 2 only for full radius.
// LG_GRAD=1 uses textureGrad, for hosts with an anisotropic sampler.
// LG_FINE=1 needs desktop GL or Vulkan. Keep 0 in packs that target OpenGL ES.
//
// All lengths are physical output pixels, origin top left. Output is premultiplied.

#ifndef LG_PASS
#define LG_PASS 1
#endif
#ifndef LG_COUNT
#define LG_COUNT 2
#endif
#ifndef LG_MORPH_OVERLAY
#define LG_MORPH_OVERLAY 0
#endif
#ifndef LG_LINEAR
#define LG_LINEAR 0
#endif
#ifndef LG_CHROMA
#define LG_CHROMA 1
#endif
#ifndef LG_POWER
#define LG_POWER 4
#endif
#ifndef LG_GRAD
#define LG_GRAD 0
#endif
#ifndef LG_FINE
#define LG_FINE 0
#endif
#ifndef LG_CONTOUR
#define LG_CONTOUR 0
#endif
// Qt Quick's own vertex shader has no 300 es variant, so every OpenGL ES context gets ESSL 100.
// That has no textureSize, and Mesa lacks its textureLod extension.
#if defined(QSHADER_GLSL_ES) && QSHADER_GLSL_VERSION < 300
#define LG_LEGACY 1
#else
#define LG_LEGACY 0
#endif
#if LG_PASS < 1 || LG_PASS > 3 || LG_COUNT < 2 || LG_COUNT > 4
#error Invalid LG_PASS or LG_COUNT
#endif
#if (LG_POWER != 2 && LG_POWER != 4) || LG_CONTOUR < 0 || LG_CONTOUR > 2
#error Invalid LG_POWER or LG_CONTOUR
#endif
#define LG_OVERLAY (LG_PASS == 2 || (LG_PASS == 3 && LG_MORPH_OVERLAY))
#define LG_SPLIT (LG_CHROMA && LG_PASS == 1 && !LG_LEGACY)

layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;

// Identical offsets in every variant, 288 bytes. Bind vector4d from QML, never a color:
// Qt would premultiply it. RGB triples are linear. An unbound matKey turns the glass gray.
layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;      //   0
    float qt_Opacity;    //  64   applied once, to premultiplied output
    float radiusPx;      //  68   quartic corner radius, >= 1
    float bevelPx;       //  72   bevel width, >= 1
    float mergePx;       //  76   positive smin support, pass 3
    vec4 frame;          //  80   padded quad width, height, last mip, hair width
    vec4 shape0;         //  96   center.xy, half extents.zw, relative to quad
    vec4 shape1;         // 112   pass 3 only. Shorter half extent = capsule radius
    vec4 shape2;         // 128
    vec4 shape3;         // 144
    vec4 sourceMap;      // 160   origin in texels, signed texels per output px
    vec4 optical;        // 176   thickness/bend strength, RGB dispersion, vibrancy, rim light
    vec4 legibility;     // 192   target gray (0/1), knee (>=0.99 disables), span, overlay scrim
    vec4 overlay;        // 208   w = hair alpha. Sampled: xyz = flat optical depths.
                         //       Zero tap: xyz = estimated Y, body alpha, linear gray.
    vec4 matFilm;        // 224   surfaceContainer rgb, film amount f
    vec4 matKey;         // 240   key light tint, cap on max(rgb)-min(rgb) (when legibility active)
    vec4 matBounce;      // 256   opposite edge tint, blur floor in mip levels
    vec4 pointerLight;   // 272   unit direction towards the pointer, extra key weight, 0
};

#if !LG_OVERLAY
layout(binding = 1) uniform sampler2D backdrop;
#endif

const vec3 LUMA = vec3(0.2126, 0.7152, 0.0722);
const vec2 KEY_LIGHT = vec2(-0.70710678, -0.70710678); // 315 deg top-left Apple diagonal specular
const float LENS_IOR = 1.50;
const float LENS_DISPERSION = 0.14; // physical glass dispersion spread per unit optical.y
const float EPS = 1e-8;

float sq(float x) { return x * x; }
float fourth(float x) { return sq(sq(x)); }
float sat(float x) { return clamp(x, 0.0, 1.0); }

// ESSL 100 / GLSL 120 safe, branchless exact tanh.
float safeTanh(float x) {
    float c = clamp(x, -8.0, 8.0);
    float e = exp(-2.0 * abs(c));
    return sign(c) * (1.0 - e) / (1.0 + e);
}

// Smallest half-extent across active shapes.
float minHalfExtent() {
    float m = min(shape0.z, shape0.w);
#if LG_PASS == 3
    m = min(m, min(shape1.z, shape1.w));
#if LG_COUNT >= 3
    m = min(m, min(shape2.z, shape2.w));
#endif
#if LG_COUNT >= 4
    m = min(m, min(shape3.z, shape3.w));
#endif
#endif
    return max(m, 1.0);
}

// Uniform bounds. A bevel wider than a tight corner can fold the ray map.
// For morphs use the smallest active capsule in the whole group.
float bevelWidth() {
    float m = minHalfExtent();
#if LG_PASS == 3
    return min(max(1.0, bevelPx), 0.90 * m);
#else
    return min(max(1.0, bevelPx), min(max(1.0, radiusPx), 0.90 * m));
#endif
}

vec3 encodeOutput(vec3 c) {
#if LG_LINEAR
    return c;
#else
    // Both operands of mix must be finite, including at OLED black.
    return mix(12.92 * c, 1.055 * pow(max(c, vec3(0.0)), vec3(1.0 / 2.4)) - 0.055,
               greaterThan(c, vec3(0.0031308)));
#endif
}

#if !LG_OVERLAY
vec3 decodeInput(vec3 c) {
#if LG_LINEAR
    return c;
#else
    return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)),
               greaterThan(c, vec3(0.04045)));
#endif
}
#endif

// d is negative inside. g is the actual gradient, including its length.
// Normalizing it directly at a liquid neck saddle would create a singularity.
struct Field {
    float d;
    vec2 g;
};

// C2 compact polynomial min. w is the derivative with respect to a. The
// tie has w=1/2 and a depression k/6. k is strictly positive and constant.
float mergeWeight(float a, float b, float k, out float w) {
    float h = max(1.0 - abs(a - b) / k, 0.0);
    w = 0.5 - 0.5 * sign(a - b) * (1.0 - h * h);
    return min(a, b) - (k / 6.0) * h * h * h;
}

#if LG_PASS == 3
Field capsule(vec2 p, vec4 box) {
    float r = min(box.z, box.w);
    vec2 e = box.zw - r;
    vec2 v = p - box.xy;
    v -= clamp(v, -e, e); // vector from the nearest point of the axis segment
    float v2 = dot(v, v);
    return Field(sqrt(v2) - r, v * inversesqrt(max(v2, EPS)));
}

Field unite(Field a, Field b, float k) {
    float w;
    float d = mergeWeight(a.d, b.d, k, w);
    return Field(d, mix(b.g, a.g, w));
}

Field geometry(vec2 p, float width) {
    // Fix the grouping by control identity, even as centers cross.
    float k = max(mergePx, 0.001);
    Field ab = unite(capsule(p, shape0), capsule(p, shape1), k);
#if LG_COUNT == 4
    Field cd = unite(capsule(p, shape2), capsule(p, shape3), k);
    return unite(ab, cd, k);
#elif LG_COUNT == 3
    return unite(ab, capsule(p, shape2), k);
#else
    return ab;
#endif
}
#else
// Invert the translated fourth-power contour. a = abs(p-center)-halfSize.
// The two positive corner coordinates are z+b and z-b. Their fourth powers
// sum to r^4, a quadratic in z^2. Clamping b handles straight edges too.
// dr is the derivative of the effective radius in this folded quadrant.
Field translated(vec2 a, float r, vec2 dr, vec2 quadrant) {
    float b = clamp(0.5 * (a.x - a.y), -0.5 * r, 0.5 * r);
#if LG_POWER == 4
    float z = sqrt(max(0.0, sqrt(0.5 * fourth(r) + 8.0 * fourth(b)) - 3.0 * b * b));
#else
    float z = sqrt(max(0.0, 0.5 * r * r - b * b));
#endif
    float d = max(a.x, a.y) - abs(b) + (r - z);
    vec2 u = vec2(z + b, z - b);
#if LG_POWER == 4
    vec2 c = u * u * u;
    float rPower = r * r * r;
#else
    vec2 c = u;
    float rPower = r;
#endif
    float invSum = 1.0 / (c.x + c.y); // r > 0
    vec2 grad = c * invSum + (1.0 - rPower * invSum) * dr;
    return Field(d, quadrant * grad);
}

// Return the radius of the concentric contour through this pixel and its
// derivative in the folded quadrant. Only the inactive medial axis is singular.
Field concentric(vec2 a, float m) {
    vec2 q = max(a + m, vec2(0.0));
#if LG_POWER == 4
    vec2 q2 = q * q;
    float s = sqrt(sqrt(dot(q2, q2)));
    return Field(s, q2 * q / max(s * s * s, EPS));
#else
    float s = length(q);
    return Field(s, q / max(s, EPS));
#endif
}

Field geometry(vec2 p, float width) {
    vec2 v = p - shape0.xy;
    vec2 a = abs(v) - shape0.zw;
    vec2 quadrant = sign(v);
    float m = min(shape0.z, shape0.w);
    float r = clamp(radiusPx, 1.0, m);
#if LG_CONTOUR == 2
    Field cap = concentric(a, m);
    return Field(cap.d - m, quadrant * cap.g);
#else
    float edge = max(a.x, a.y);

    // F <= edge + (1 - 2^(-1/power))*r. No part of the bevel or AA can
    // see deeper than this test. Only the flat continuation is truncated.
    if (edge < -width - (LG_POWER == 4 ? 0.16 : 0.30) * r - 1.0)
        return Field(-width - 2.0, vec2(0.0));
    if (abs(a.x - a.y) >= r)
        return Field(edge, quadrant * vec2(step(a.y, a.x), step(a.x, a.y)));

    vec2 dr = vec2(0.0);
#if LG_CONTOUR == 0
    // Full-radius shapes stay concentric. For other shapes smooth only
    // the transition to concentric insets, never the visible outline.
    if (m - r < width + 2.0) {
        Field cap = concentric(a, m);
        float k = min(2.0, min(0.25 * r, m - r));
        if (m == r || cap.d <= r - k)
            return Field(cap.d - m, quadrant * cap.g);
        float w;
        r = mergeWeight(cap.d, r, k, w);
        dr = w * cap.g;
    }
#endif
    return translated(a, r, dr, quadrant);
#endif
}
#endif

// ---- Kube convex squircle dome + finite glassThickness Snell refraction ---
// Surface profile: h(x) = (1 - (1 - x)^4)^(1/4) = (1 - t^4)^(1/4),
// C^3-continuous into the flat interior (t = 0) with analytic normal (-t^3, h^3).
struct Surface {
    float t;       // 0 at flat interior, 1 at outer silhouette
    float h;       // normalized convex squircle dome height in [0, 1]
    vec2 normal;   // 2D cross-section unit normal (inward <= 0, up >= 0)
};

Surface dome(Field f, float width) {
    float t = sat(1.0 + f.d / width);
    float t2 = t * t;
    float t4 = t2 * t2;
    float h2 = sqrt(max(1.0 - t4, 0.0));
    float h = sqrt(h2);
    float h3 = h * h2;
    vec2 nRaw = vec2(-(t * t2), h3);
    vec2 normal = nRaw * inversesqrt(max(dot(nRaw, nRaw), EPS));
    return Surface(t, h, normal);
}

#if !LG_OVERLAY
// Exact branchless Snell refraction of incident ray (0, -1) into glass of index ior >= 1,
// landing across optical depth surfacePx = bezelPx * h + glassThicknessPx.
float lensBendPx(vec2 n, float surfacePx, float ior, float gain, float capPx) {
    float eta = 1.0 / ior;
    float dotNI = -n.y;
    float k = max(1.0 - eta * eta * (1.0 - dotNI * dotNI), 0.0);
    float factor = eta * dotNI + sqrt(k);
    vec2 ray = vec2(-factor * n.x, -eta - factor * n.y);
    float runPx = surfacePx * ray.x / max(-ray.y, 1e-3);
    return capPx * safeTanh(gain * runPx / max(capPx, 1e-3));
}

struct Ray {
    vec2 shiftG;      // subtract this OUTWARD vector from p (samples inward)
#if LG_SPLIT
    vec2 shiftR;
    vec2 shiftB;
    float dispActive; // > 0 when physical R/B dispersion is active
#endif
    float path;       // relative optical depth for optional Beer-Lambert absorption
};

Ray traceRay(Field f, Surface s, float width) {
#if LG_PASS != 3
    if (s.t == 0.0) {
#if LG_SPLIT
        return Ray(vec2(0.0), vec2(0.0), vec2(0.0), 0.0, 1.0);
#else
        return Ray(vec2(0.0), 1.0);
#endif
    }
#endif
    float g2 = dot(f.g, f.g);
#if LG_PASS == 3
    // Unit outward on capsules; smoothly vanishes at a liquid-neck saddle (0 branches).
    vec2 dir = f.g * inversesqrt(max(g2, 0.04));
#else
    vec2 dir = f.g * inversesqrt(max(g2, EPS));
#endif

    // Map optical.x cleanly from flat (0.0) to rich Kube droplet slab (0.76..1.8+):
    // glassThicknessPx = bevelPx * (1.2 + 1.4 * optical.x).
    float strength = clamp(optical.x, 0.0, 2.5);
    float thicknessPx = width * (1.2 + 1.4 * strength);
    float surfacePx = width * s.h + thicknessPx;
    float gain = (1.85 * strength) / (1.0 + 0.50 * strength);
    float capPx = min(width * (1.75 + 0.35 * strength), 1.85 * minHalfExtent());

    float bendG = lensBendPx(s.normal, surfacePx, LENS_IOR, gain, capPx);
    float path = surfacePx / max(width + thicknessPx, 1.0);
#if LG_SPLIT
    float disp = clamp(optical.y, 0.0, 0.60);
    float spread = disp * LENS_DISPERSION;
    float bendR = lensBendPx(s.normal, surfacePx, max(LENS_IOR - spread, 1.0), gain, capPx);
    float bendB = lensBendPx(s.normal, surfacePx, LENS_IOR + spread, gain, capPx);
    float active = step(1e-5, spread * strength * s.t);
    return Ray(dir * bendG, dir * bendR, dir * bendB, active, path);
#else
    return Ray(dir * bendG, path);
#endif
}

vec2 sourceSize() {
#if LG_LEGACY
    // Exact when the source covers the padded quad
    return frame.xy * abs(sourceMap.zw);
#else
    return vec2(textureSize(backdrop, 0));
#endif
}

vec3 sampleScene(vec2 p, Ray ray) {
    vec2 size = sourceSize();
    vec2 invSize = 1.0 / size;
    vec2 scale = sourceMap.zw;
    vec2 mapped = (p - ray.shiftG) * scale;
    vec2 center = sourceMap.xy + mapped;

    // Differentiate the UNCLAMPED, WARPED map in source texels in uniform control flow.
#if LG_FINE
    vec2 dx = dFdxFine(mapped);
    vec2 dy = dFdyFine(mapped);
#else
    vec2 dx = dFdx(mapped);
    vec2 dy = dFdy(mapped);
#endif
#if LG_GRAD
    vec2 gx = dx * invSize;
    vec2 gy = dy * invSize;
#else
    float rho2 = max(dot(dx, dx), dot(dy, dy)) + abs(dot(dx, dy));
    float density = max(abs(scale.x), abs(scale.y));
    rho2 = max(rho2, sq(density));
    // Keep refracted details crisp inside small convex droplets while preventing
    // high-frequency shimmer and honoring matBounce.w blur floor on frosted sheets.
    float lod = min(frame.z, max(0.25 * log2(max(1.0, rho2)), matBounce.w));
#endif

    // Strictly clamp inside valid texel centers [0.5, size - 0.5] for zero edge smear.
    vec2 lo = vec2(0.5);
    vec2 hi = size - lo;
    vec2 green = clamp(center, lo, hi);
#if LG_GRAD
    vec3 c = decodeInput(textureGrad(backdrop, green * invSize, gx, gy).rgb);
#elif LG_LEGACY
    float automatic = 0.5 * log2(max(EPS, max(dot(dx, dx), dot(dy, dy))));
    vec3 c = decodeInput(texture(backdrop, green * invSize, lod - automatic).rgb);
#else
    vec3 c = decodeInput(textureLod(backdrop, green * invSize, lod).rgb);
#endif

#if LG_SPLIT
    // Physical Snell RGB dispersion (IOR = 1.50 +/- 0.14 * optical.y).
    // Starts smoothly from zero separation at optical.y = 0 (zero threshold step).
    if (ray.dispActive > 0.0) {
        vec2 r = clamp(sourceMap.xy + (p - ray.shiftR) * scale, lo, hi);
        vec2 b = clamp(sourceMap.xy + (p - ray.shiftB) * scale, lo, hi);
#if LG_GRAD
        vec3 side = vec3(textureGrad(backdrop, r * invSize, gx, gy).r,
                         0.0,
                         textureGrad(backdrop, b * invSize, gx, gy).b);
#else
        vec3 side = vec3(textureLod(backdrop, r * invSize, lod).r,
                         0.0,
                         textureLod(backdrop, b * invSize, lod).b);
#endif
        c.rb = decodeInput(side).rb;
    }
#endif
    return c;
}

// ---- Crystal-clear Kube / Apple iOS 26 droplet transmission ---------------
// Zero muddy grey dimming: vivid crystal vibrancy + subtle glossy clarity lift
// on clear droplets, while preserving contrast caps on ink-protected surfaces.
vec3 transmit(vec3 c, float path) {
    vec3 tau = min(vec3(0.06), overlay.xyz * path);
    vec3 transmitted = c * (1.0 - tau * (1.0 - 0.5 * tau));
    float y = dot(transmitted, LUMA);
    float inkProtected = step(legibility.y, 0.99);

    // Clear droplets (legibility.y >= 0.99): boost vibrancy (>= 1.18x) so green switch
    // tracks, blue sliders, and icons glow vividly through the liquid lens.
    // Ink-protected sheets: respect matKey.w chroma cap for WCAG readability.
    float spread = max(max(transmitted.r, transmitted.g), transmitted.b)
                 - min(min(transmitted.r, transmitted.g), transmitted.b);
    float clearSat = max(optical.z, 1.18);
    float sheetSat = min(optical.z, matKey.w / max(EPS, spread));
    float saturation = mix(clearSat, sheetSat, inkProtected);

    vec3 vivid = max(mix(vec3(y), transmitted, saturation), vec3(0.0));
    // Subtle crystal clarity lift on mid/bright scenes (leaves OLED black untouched).
    float clearLift = 1.0 + 0.04 * (1.0 - inkProtected) * (1.0 - sat(matFilm.w * 4.0))
                          * smoothstep(0.04, 0.45, y);
    vec3 face = clamp(vivid * clearLift, 0.0, 1.0);
    return clamp(mix(face, matFilm.rgb, matFilm.w), 0.0, 1.0);
}

// Guard final linear luminance ONLY when legibility.y < 0.99 (branchless).
// Clear droplets with legibility.y >= 0.99 pass through 100% untouched.
vec3 protectInk(vec3 c) {
    float active = step(legibility.y, 0.99);
    float y = dot(c, LUMA);
    float target = legibility.x;
    float risk = mix(y, 1.0 - y, target);
    float above = max(risk - legibility.y, 0.0);
    float alpha = active * sq(above) / max(EPS, risk * (above + legibility.z));
    return mix(c, vec3(target), alpha);
}
#endif

// ---- Crisp Apple iOS 26 opposing-diagonal crystal specular rim ------------
// Razor-crisp ~1.35 px physical inner white catchlight peaking at top-left (315 deg)
// and opposing bottom-right (135 deg) arcs, plus tight micro-lip Fresnel sheen.
// Zero muddy dark shadow smear.
struct Light {
    vec3 tint;
    float shine;
};

Light lighting(Field f, float d, Surface s, float y) {
#if LG_PASS != 3
    if (s.t == 0.0)
        return Light(vec3(1.0), 0.0);
#endif
    vec2 n = f.g * inversesqrt(max(dot(f.g, f.g), EPS));
    float c1 = max(dot(n, KEY_LIGHT), 0.0);
    float c2 = max(dot(n, -KEY_LIGHT), 0.0);
    float ptr = max(dot(n, pointerLight.xy), 0.0);

    // Avoid pow(0, p) (undefined in ESSL 100 / some GL drivers).
    float c1Arc = c1 * c1;
    float c2Arc = c2 * c2 * sqrt(c2);
    float ptrArc = ptr * ptr * sqrt(ptr);
    float arc = 0.16 + 0.84 * c1Arc + 0.58 * c2Arc + pointerLight.z * ptrArc;

    // Razor-crisp ~1.35 px inner specular rim + tight crystal wall micro-lip.
    float rim1px = smoothstep(-1.75, -0.55, d);
    float microLip = exp(min(d, 0.0) * 0.85) * s.t;

    // Adapt linear specular intensity smoothly for light vs dark backdrops
    // (pure #ffffff catchlight on light mode, pearlescent crystal on dark mode).
    float lumAdapt = smoothstep(0.04, 0.55, y);
    float rimGain = mix(0.28, 0.86, lumAdapt);
    float lipGain = mix(0.04, 0.14, lumAdapt);
    float shine = sat((rim1px * rimGain + microLip * lipGain) * arc * optical.w);

    vec3 tint = clamp(matKey.rgb, 0.0, 1.0);
    return Light(tint, shine);
}

void main() {
    vec2 p = qt_TexCoord0 * frame.xy;
    float width = bevelWidth();
    Field f = geometry(p, width);
    Surface s = dome(f, width);

    // Linear one-device-pixel reconstruction. Limit sharpening at an exact
    // saddle where distance/|gradient| alone would be undefined.
    float d = f.d * inversesqrt(max(dot(f.g, f.g), 0.25));
    float cover = sat(0.5 - d);
    float outer = sat(0.5 + frame.w - d);
    float ring = (outer - cover) * overlay.w; // exterior only, disjoint AA

#if LG_OVERLAY
    // Zero taps cannot observe or refract other clients. Only the host can
    // supply a luminance estimate and a conservative scrim for protected ink.
    float y = sat(overlay.x);
    Light light = lighting(f, d, s, y);
    // Premultiplied linear layers, back to front: body, film, specular reflection.
    float a = overlay.y;
    vec3 c = vec3(overlay.z * a);
    c = mix(c, matFilm.rgb, matFilm.w);
    a = mix(a, 1.0, matFilm.w);
    c = mix(c, light.tint, light.shine);
    a = mix(a, 1.0, light.shine);
    // Encode straight RGB before premultiplication. Apply the safety scrim
    // in the ACTUAL destination blend space, last of all face operations.
    vec3 premul = encodeOutput(clamp(c / max(a, EPS), 0.0, 1.0)) * a;
    premul = mix(premul, vec3(legibility.x), legibility.w);
    a = mix(a, 1.0, legibility.w);
    vec4 face = vec4(premul, a);
#else
    Ray ray = traceRay(f, s, width);
    vec3 raw = sampleScene(p, ray);
    float y = dot(raw, LUMA);
    vec3 body = transmit(raw, ray.path);
    Light light = lighting(f, d, s, y);
    body = mix(body, light.tint, light.shine);
    vec4 face = vec4(encodeOutput(protectInk(body)), 1.0);
#endif

    // Crisp neutral dark outer hairline frames the glowing white inner specular rim cleanly.
    vec4 hair = vec4(0.0, 0.0, 0.0, 1.0);
    fragColor = qt_Opacity * (cover * face + ring * hair);
}
