#pragma once

// ESSL 3.20. The glass is IPR's Glass.glsl with UiUi's highlight layer, ported 1:1
// (MIT, ktiays, see LICENSE.uiui-ipr), and our bevel catchlight on top. Function and parameter names are IPR's.
// D1 captures the fine level, pixel by pixel, D2 builds the coarse level at half the size and its mips, F finishes.
// Work buffer row 0 is the top row, so gl_FragCoord.xy is a monitor pixel in every pass.
namespace lumen::glass::shaders {

inline constexpr char vertex[] = R"(#version 320 es
uniform highp vec4 rect;   // pixels in the target
uniform highp vec2 extent; // target size
void main() {
    highp vec2 corner = vec2(float(gl_VertexID & 1), float(gl_VertexID >> 1));
    gl_Position = vec4(mix(rect.xy, rect.zw, corner) / extent * 2.0 - 1.0, 0.0, 1.0);
}
)";

// Display values throughout, as in IPR. LG_CAPTURE 1: the fine level from the work
// buffer, mirrored at the edge of the readable window, 2: at half the size what was drawn over another picture, without
// that picture, as far as the alpha says. LG_CAPTURE 0: IPR's 9-tap
// binomial step [1/4 1/2 1/4] x [1/4 1/2 1/4] of 2x2 boxes, from any level to the next.
inline constexpr char down[] = R"(
precision highp float;
uniform sampler2D source;
uniform highp vec2 extent; // the target, also read by the vertex stage
uniform vec4 window;       // readable source texels, capture only
uniform vec2 origin;       // source texel at the target's first corner, capture only
layout(location = 0) out vec4 fragColor;

#if LG_CAPTURE
#if LG_CAPTURE == 2
uniform sampler2D covered;
#define TEXEL vec4
#else
#define TEXEL vec3
#endif
TEXEL tap(vec2 p, vec2 lo, vec2 hi, vec2 invTexSize) {
    p = mix(p, 2.0 * lo - p, lessThan(p, lo));
    p = mix(p, 2.0 * hi - p, greaterThan(p, hi));
    p = clamp(p, lo, hi);
    vec2 uv = p * invTexSize;
#if LG_CAPTURE == 2
    vec4 all = clamp(textureLod(source, uv, 0.0), 0.0, 1.0);
    vec3 rgb = all.a < 1.0 ? max(all.rgb - (1.0 - all.a) * textureLod(covered, uv, 0.0).rgb, 0.0) : all.rgb;
    return vec4(rgb, all.a);
#else
    return clamp(textureLod(source, uv, 0.0).rgb, 0.0, 1.0);
#endif
}
void main() {
    vec2 lo = window.xy + 0.5, hi = window.zw - 0.5;
    vec2 invTexSize = 1.0 / vec2(textureSize(source, 0));
#if LG_CAPTURE == 1
    fragColor = vec4(tap(origin + gl_FragCoord.xy, lo, hi, invTexSize), 1.0);
#else
    vec2 p = origin + 2.0 * gl_FragCoord.xy;
    fragColor = 0.125 * (4.0 * tap(p, lo, hi, invTexSize)
                            + tap(p + vec2(-1.0, -1.0), lo, hi, invTexSize)
                            + tap(p + vec2( 1.0, -1.0), lo, hi, invTexSize)
                            + tap(p + vec2(-1.0,  1.0), lo, hi, invTexSize)
                            + tap(p + vec2( 1.0,  1.0), lo, hi, invTexSize));
#endif
}
#else
vec4 tap(vec2 uv) { return textureLod(source, uv, 0.0); } // LOD 0 is the source's base level
void main() {
    vec2 s = 1.0 / extent, uv = gl_FragCoord.xy * s;
    vec4 cardinal = tap(uv - vec2(s.x, 0.0)) + tap(uv + vec2(s.x, 0.0)) + tap(uv - vec2(0.0, s.y)) + tap(uv + vec2(0.0, s.y));
    vec4 diagonal = tap(uv - s) + tap(uv + vec2(-s.x, s.y)) + tap(uv + vec2(s.x, -s.y)) + tap(uv + s);
    fragColor = 0.25 * tap(uv) + 0.125 * cardinal + 0.0625 * diagonal;
}
#endif
)";

// The mean backdrop under one card, in 4 x 4 texels of 8 x 8 taps each.
inline constexpr char luma[] = R"(
precision highp float;
uniform sampler2D source;    // the coarse level with its mips
uniform highp vec2 extent;   // the atlas, read by the vertex stage
uniform vec4 window;         // the card in the source: corner and size
uniform vec2 origin;         // first texel of this card
uniform float lod;
layout(location = 0) out vec4 fragColor;
void main() {
    vec2 cell = floor(gl_FragCoord.xy - origin);
    vec3 sum = vec3(0.0);
    for (int i = 0; i < 64; ++i)
        sum += textureLod(source, window.xy + window.zw * (cell + (vec2(i & 7, i >> 3) + 0.5) / 8.0) / 4.0, lod).rgb;
    fragColor = vec4(sum / 64.0, 1.0);
}
)";

// A picture, over another one by so much.
inline constexpr char fade[] = R"(
precision highp float;
uniform sampler2D source;
uniform highp vec2 extent; // the target, read by the vertex stage
uniform float lod;         // how much of it
layout(location = 0) out vec4 fragColor;
void main() { fragColor = vec4(texelFetch(source, ivec2(gl_FragCoord.xy), 0).rgb * lod, lod); }
)";

// What the levels D1 and D2 were made of, out of focus, to be blended over the picture it was drawn on. A level spreads
// 1.95 pixels times two for each one further down; between two of them the variances mix, and below the first one it lies
// over the sharp picture. The levels are coarse, so they are read with a cubic B-spline, in four taps.
inline constexpr char defocus[] = R"(
precision highp float;
uniform sampler2D fineLevel;
uniform sampler2D coarseLevel;
uniform sampler2D sharp;   // the same before, and with the picture below it
uniform highp vec2 extent; // the target, read by the vertex stage
uniform vec4 window;       // 1 / pixels under the levels (xy), level (z), next mix (w)
uniform vec4 aux;          // fine tap mip size (xy), next tap mip size (zw)
uniform float lod;         // over = min(variance / fineLevel, 1.0)
layout(location = 0) out vec4 fragColor;
vec4 cubic(sampler2D level, float mip, vec2 uv, vec2 size) {
    vec2 invSize = 1.0 / size;
    vec2 p = uv * size - 0.5, f = fract(p), g = 1.0 - f;
    p -= f;
    vec2 w0 = g * g * g / 6.0, w1 = 2.0 / 3.0 - 0.5 * f * f * (2.0 - f), w3 = f * f * f / 6.0, w2 = 1.0 - w0 - w1 - w3;
    vec2 a = w0 + w1, b = w2 + w3, lo = (p - 0.5 + w1 / a) * invSize, hi = (p + 1.5 + w3 / b) * invSize;
    return a.y * (a.x * textureLod(level, lo, mip) + b.x * textureLod(level, vec2(hi.x, lo.y), mip))
         + b.y * (a.x * textureLod(level, vec2(lo.x, hi.y), mip) + b.x * textureLod(level, hi, mip));
}
void main() {
    vec2 uv = gl_FragCoord.xy * window.xy;
    float level = window.z;
    float next = window.w;
    vec4 fine = level < 0.5 ? cubic(fineLevel, 0.0, uv, aux.xy) : cubic(coarseLevel, level - 1.0, uv, aux.xy);
    vec4 layer = next > 0.0 ? mix(fine, cubic(coarseLevel, level, uv, aux.zw), next) : fine;
    // The target may have eight bits, and a dark wallpaper would band
    vec3 color = layer.rgb + layer.a * (fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)))) - 0.5) / 255.0;
    vec3 rgb = lod < 1.0 ? mix(texelFetch(sharp, ivec2(gl_FragCoord.xy), 0).rgb, color, lod) : color;
    fragColor = vec4(rgb, 1.0 - lod * (1.0 - layer.a));
}
)";

// LG_POWER 2, 4, 3 (continuous G2/G3 corner) or 0 (any): the corner norm of the card. LG_CUT 1: glass of a window, which ends where the window does.
inline constexpr char finish[] = R"(
precision highp float;
uniform sampler2D fineLevel;
uniform sampler2D coarseLevel; // with mips
uniform highp vec2 extent;      // the monitor, also read by the vertex stage
uniform vec4 u[31];
uniform vec4 aux; // fillLod, bleedLod, invFineW, invFineH
// Lengths are points unless a name says px. Distances are negative inside.
#define frame         u[0]  // paint origin px, backdrop (-1 = opaque plate), px per point
#define shape0        u[1]  // center and half extents px, relative to the paint origin
#define shape1        u[2]  // radius px, corner power, opacity, gradient ovalization
#define sourceMap     u[3]  // texels of the fine level: offset, per px
#define refraction    u[4]  // inner amount, inner height, outer amount, outer height
#define outerAndBlur  u[5]  // outer band start, end, opacity, base sigma
#define blurDistances u[6]
#define blurWidths    u[7]
#define blurFill      u[8]  // sigma, darken, lighten, normal
#define faceMatrix0   u[9]
#define faceMatrix1   u[10]
#define faceMatrix2   u[11]
#define faceAndClamp  u[12] // face opacity, luminance ceiling, blur base, plate luma
#define bleedMatrix0  u[13]
#define bleedMatrix1  u[14]
#define bleedMatrix2  u[15]
#define bleedParams   u[16] // amount, height, sigma, opacity
#define bleedBand     u[17] // band start, end, darken blend (between 0 and 1 while the tone fades)
#define windowCorners u[17].w // which corners are those of the window, in bits; 0: all are the card's own
#define dispersion    u[18] // amount, height, offset
#define directions    u[19] // dispersion cos, sin, light x, y
#define rimGeometry   u[20] // height, offset, cos spread, amount
#define rimStyle      u[21] // color bias, exterior extension, ring opacity, ring interior mask
#define ringGeometry  u[22] // offset x, y, stroke width, blur radius
#define keyLight      u[23] // height, cos spread, bias, curvature
#define diffuseLight  u[24] // height, cos spread, bias
#define catchlight    u[25] // white next to the light, far from it, unused, px per bevel unit
#define fillRamp      u[26].xy // the wide blur at the outline, and the depth where it is blurFill.x
#define contour       u[26] // the two above, tint around the light, shade behind the gleam
#define spot          u[27] // light from the center, its height, its distance to the outline
#define dropShadow    u[28] // offset down, radius, opacity
#define windowBox     u[29] // center and half extents px of the window, relative to the paint origin
#define windowCut     u[30] // its corner radius px and power, light left by its dimming
layout(location = 0) out vec4 fragColor;
layout(location = 1) out vec4 mirrorColor; // discarded without an attachment

const float kEps = 1e-6;
const float kInverseSqrt2 = 0.70710678;
const vec3 kRec709Luma = vec3(0.2126, 0.7152, 0.0722);

float saturate(float v) { return clamp(v, 0.0, 1.0); }

// ---- field ----------------------------------------------------------------

// The radius of the corner on the side of v from the middle. Of a card that ends in corners of its window only those are round.
bool windowCorner(vec2 v) {
#if LG_CUT
    return (int(windowCorners) >> ((v.x > 0.0 ? 1 : 0) + (v.y > 0.0 ? 2 : 0)) & 1) == 1;
#else
    return false;
#endif
}
float cornerRadius(vec2 v) {
    float r = min(shape1.x, min(shape0.z, shape0.w));
#if LG_CUT
    return windowCorners > 0.0 && !windowCorner(v) ? 0.0 : r;
#else
    return r;
#endif
}

#if LG_POWER == 3
// IPR / Apple G2/G3 continuous corner (20 deg cubic-Bezier shoulders + 50 deg circular arc, E = 1.516390).
const float kContE = 1.516390;
const float kContInset = 0.516390;
const float kContInvE = 1.0 / 1.516390;
const float kContBlendScale = 1.0 / 0.516390;

float contQuartic(float t) {
    return (((-0.5398552 * t + 1.8142069) * t - 1.9336953) * t + 0.3369532) * t + 0.4460091;
}

float contCircOffset(vec2 u) {
    vec2 local = max(kContE * u - kContInset, vec2(0.0));
    return length(local) * kContInvE - kContInvE;
}

float contBoxValue(vec2 p, vec2 halfSize, float r) {
    if (r <= 0.0) {
        vec2 d = abs(p) - halfSize;
        return length(max(d, vec2(0.0))) + min(max(d.x, d.y), 0.0);
    }
    vec2 blend = clamp((kContE - halfSize / r) * kContBlendScale, 0.0, 1.0);
    float er = kContE * r;
    vec2 q = abs(p) - halfSize + er;
    if (min(q.x, q.y) <= 0.0)
        return max(q.x, q.y) - er;
    vec2 u = q / er;
    float big = max(u.x, u.y);
    float t = min(u.x, u.y) / max(big, kEps);
    float invRho = 1.0 - t * t * contQuartic(t);
    float val = length(u) - 1.0 / invRho;
    float w = u.y > u.x ? blend.x : blend.y;
    if (w > 0.0)
        val = mix(val, contCircOffset(u), w);
    return er * val;
}

float contDistanceGrad(vec2 p, vec2 halfSize, float r, out vec2 grad) {
    float er = kContE * r;
    vec2 q = abs(p) - halfSize + er;
    if (r <= 0.0 || min(q.x, q.y) <= 0.0) {
        grad = q.x > q.y ? vec2(1.0, 0.0) : vec2(0.0, 1.0);
        return max(q.x, q.y) - er;
    }
    const float eps = 0.05;
    vec2 ap = abs(p);
    float d0 = contBoxValue(ap, halfSize, r);
    float gx = (contBoxValue(ap + vec2(eps, 0.0), halfSize, r) - contBoxValue(ap - vec2(eps, 0.0), halfSize, r)) * (0.5 / eps);
    float gy = (contBoxValue(ap + vec2(0.0, eps), halfSize, r) - contBoxValue(ap - vec2(0.0, eps), halfSize, r)) * (0.5 / eps);
    float gl = max(length(vec2(gx, gy)), 0.5);
    grad = vec2(gx, gy) / gl;
    return d0 / gl;
}
#else
// Length of v >= 0 in the card's corner norm, and its gradient.
float lpNorm(vec2 v, out vec2 grad) {
#if LG_POWER == 2
    float s = length(v);
    grad = v / max(s, kEps);
    return s;
#elif LG_POWER == 4
    vec2 v2 = v * v;
    float s = sqrt(sqrt(dot(v2, v2)));
    grad = v2 * v / max(s * s * s, kEps);
    return s;
#else
    float power = shape1.y;
    float big = max(max(v.x, v.y), kEps);
    vec2 n = v / big;
    float s = pow(pow(n.x, power) + pow(n.y, power), 1.0 / power);
    grad = pow(n / s, vec2(power - 1.0));
    return s * big;
#endif
}
#endif

vec2 ovalizeNormal(vec2 px, vec2 grad) {
    vec2 halfSize = shape0.zw;
    vec2 ellipse = vec2(px.x, halfSize.x * px.y / max(halfSize.y, kEps));
    float squared = dot(ellipse, ellipse);
    vec2 mixed = mix(grad, squared > 0.0 ? ellipse * inversesqrt(squared) : grad, shape1.w);
    float mixedSquared = dot(mixed, mixed);
    return mixedSquared > kEps ? mixed * inversesqrt(mixedSquared) : grad;
}

float elementDistance(vec2 px) {
    vec2 halfSize = shape0.zw;
    float r = cornerRadius(px);
#if LG_POWER == 3
    vec2 grad;
    return contDistanceGrad(px, halfSize, r, grad) / frame.w;
#else
    vec2 q = abs(px) - halfSize + r;
    float d = max(q.x, q.y) - r;
    if (min(q.x, q.y) > 0.0) {
        vec2 grad;
        d = lpNorm(q, grad) - r;
        d *= inversesqrt(max(dot(grad, grad), 0.25));
    }
    return d / frame.w;
#endif
}

// ---- Common.glsl ----------------------------------------------------------

float gaussianShadowFalloff(float z) {
    float clamped = clamp(z, -2.0, 2.0);
    float ax = abs(clamped);
    float t = 1.0 / (1.0 + 0.3275911 * ax);
    float poly = ((((1.061405429 * t - 1.453152027) * t + 1.421413741) * t - 0.284496736) * t + 0.254829592) * t;
    float erfMag = 1.0 - poly * exp(-ax * ax);
    return saturate(0.5 - 0.5023498 * (clamped >= 0.0 ? erfMag : -erfMag));
}

// ---- Glass.glsl -----------------------------------------------------------

vec2 projectNormalToUV(vec2 normal, vec2 invFineTex) {
    return normal * (frame.w * sourceMap.zw * invFineTex);
}

float bevelDisplacement(float depth, float offset, float amount, float height) {
    if (amount == 0.0)
        return 0.0;
    float effectiveDepth = depth - offset;
    if (height <= 0.0)
        return effectiveDepth <= 0.0 ? amount : 0.0;
    if (effectiveDepth >= height)
        return 0.0;
    float t = saturate(effectiveDepth / height);
    return amount * (1.0 - sqrt(max(0.0, t * (2.0 - t))));
}

float hermiteRamp(float x, float edge0, float edge1) {
    float span = edge1 - edge0;
    if (abs(span) < kEps)
        return x >= edge0 ? 1.0 : 0.0;
    float t = saturate((x - edge0) / span);
    return t * t * (3.0 - 2.0 * t);
}

// Sigma and LOD count from the fine level, a capture of every pixel, where the base is IPR's 1.
float blurSigmaToLod(float sigma) {
    if (sigma <= 0.0)
        return max(0.0, 0.5 * log2(faceAndClamp.z));
    return 0.5 * log2(max(1.0, faceAndClamp.z + (12.0 / 11.0) * sigma * sigma));
}

float evaluateLayeredBlurSigma(float d) {
    vec4 dists = blurDistances, widths = blurWidths;
    float w = widths.x;
    if (d > dists.x) {
        if (d < dists.y) {
            float span = dists.y - dists.x;
            w = span > kEps ? mix(widths.x, widths.y, (d - dists.x) / span) : widths.y;
        } else if (d < dists.z) {
            float span = dists.z - dists.y;
            w = span > kEps ? mix(widths.y, widths.z, (d - dists.y) / span) : widths.z;
        } else if (d < dists.w) {
            float span = dists.w - dists.z;
            w = span > kEps ? mix(widths.z, widths.w, (d - dists.z) / span) : widths.w;
        } else {
            w = widths.w;
        }
    }
    return outerAndBlur.w * w;
}

// One trilinear chain in two textures.
vec3 sampleBackdrop(vec2 uv, float lod) {
    if (frame.z < 0.0)
        return vec3(faceAndClamp.w);
    if (lod >= 1.0)
        return textureLod(coarseLevel, uv, lod - 1.0).rgb;
    vec3 fine = textureLod(fineLevel, uv, 0.0).rgb;
    return lod > 0.0 ? mix(fine, textureLod(coarseLevel, uv, 0.0).rgb, lod) : fine;
}

vec3 applyColorMatrix3x4(vec3 rgb, vec4 row0, vec4 row1, vec4 row2) {
    return vec3(dot(rgb, row0.xyz), dot(rgb, row1.xyz), dot(rgb, row2.xyz)) + vec3(row0.w, row1.w, row2.w);
}

vec3 applyLuminanceCeiling(vec3 rgb, float maxLuma) {
    if (maxLuma >= 0.9999)
        return rgb;
    float luma = max(dot(rgb, kRec709Luma), 0.0);
    float scale = maxLuma / max(maxLuma + (1.0 - maxLuma) * luma, kEps);
    return rgb * scale;
}

vec3 applyFaceTransfer(vec3 rgb) {
    vec3 rolled = applyLuminanceCeiling(rgb, faceAndClamp.y);
    return applyColorMatrix3x4(rolled, faceMatrix0, faceMatrix1, faceMatrix2);
}

vec3 sampleSpectralDispersion(vec2 center, vec2 offset, float lod) {
    if (frame.z < 0.0)
        return vec3(faceAndClamp.w);
    if (dot(offset, offset) < 1e-12)
        return sampleBackdrop(center, lod);
    const float taps[5] = float[5](-1.0, -0.5, 0.0, 0.5, 1.0);
    const vec3 weights[5] = vec3[5](
        vec3(0.00, 0.00, 0.65),
        vec3(0.00, 0.25, 0.35),
        vec3(0.00, 0.50, 0.00),
        vec3(0.35, 0.25, 0.00),
        vec3(0.65, 0.00, 0.00)
    );
    vec3 accumRGB = vec3(0.0);
    if (lod >= 1.0) {
        float qlod = lod - 1.0;
        for (int i = 0; i < 5; ++i)
            accumRGB += textureLod(coarseLevel, center + taps[i] * offset, qlod).rgb * weights[i];
        return accumRGB;
    }
    if (lod <= 0.0) {
        for (int i = 0; i < 5; ++i)
            accumRGB += textureLod(fineLevel, center + taps[i] * offset, 0.0).rgb * weights[i];
        return accumRGB;
    }
    for (int i = 0; i < 5; ++i) {
        vec2 uv = center + taps[i] * offset;
        accumRGB += mix(textureLod(fineLevel, uv, 0.0).rgb, textureLod(coarseLevel, uv, 0.0).rgb, lod) * weights[i];
    }
    return accumRGB;
}

float evaluateRimHighlight(float dist, float aaWidth, float coverage, vec2 normal, float lit) {
    float height = rimGeometry.x;
    float amount = rimGeometry.w;
    if (height <= 0.0 || amount <= 0.0)
        return 0.0;
    float offset = rimGeometry.y;
    float shifted = offset + dist;
    float depth = -shifted;
    float halfWidth = aaWidth * 0.5;
    bool exteriorStroke = (offset < 0.0) && (abs(height + offset) < 1e-3);
    if (shifted >= halfWidth || (exteriorStroke ? (coverage >= 1.0) : (depth >= height + halfWidth)))
        return 0.0;
    float invWidth = 1.0 / aaWidth;
    float outerEdge = saturate(depth * invWidth + 0.5);
    float innerEdge = 1.0 - coverage;
    float radial = 1.0;
    if (!exteriorStroke) {
        innerEdge = saturate((height - depth) * invWidth + 0.5);
        float t = 1.0 - saturate(depth / height);
        radial = t * t * (3.0 - 2.0 * t);
    }
    float envelope = radial * innerEdge * outerEdge;
    float cosSpread = rimGeometry.z;
    float alignment = catchlight.x > 0.0
        ? mix(0.7, 1.0, lit)
        : abs(dot(directions.zw, normal));
    float lobe = saturate((alignment - cosSpread) / max(1.0 - cosSpread, kEps));
    return envelope * pow(lobe, 1.0 + amount);
}

float evaluateRingShadow(vec2 v, float coverage) {
    float opacity = rimStyle.z;
    float interiorMask = rimStyle.w;
    if (opacity <= 0.0 || (coverage <= 0.0 && interiorMask >= 1.0))
        return 0.0;
    float ringField = elementDistance(v + ringGeometry.xy * frame.w);
    float invRadius = 1.0 / max(ringGeometry.w, kEps);
    float r0 = ringField * invRadius;
    float r1 = r0 + ringGeometry.z * invRadius;
    float z0 = r0 * kInverseSqrt2;
    float z1 = r1 * kInverseSqrt2;
    if (max(z0, z1) <= -2.0 || min(z0, z1) >= 2.0)
        return 0.0;
    float band = saturate(gaussianShadowFalloff(z0) - gaussianShadowFalloff(z1));
    return opacity * band * mix(1.0, coverage, interiorMask);
}

// Outside the card only, where the glass does not cover it. Reads no backdrop: UiUi's is plain black.
float evaluateDropShadow(vec2 v, float coverage) {
    if (dropShadow.z <= 0.0 || coverage >= 1.0)
        return 0.0;
    float shadowField = elementDistance(v - vec2(0.0, dropShadow.x * frame.w));
    return dropShadow.z * gaussianShadowFalloff(shadowField / max(dropShadow.y, kEps));
}

vec4 applyRimLighting(vec4 composited, float highlight, vec2 sourceUV) {
    vec3 rgb = composited.rgb;
    vec3 backdrop = vec3(0.0);
    if (composited.a < 1.0) {
        backdrop = sampleBackdrop(sourceUV, 0.0);
        vec3 exterior = mix(backdrop, applyFaceTransfer(backdrop), faceAndClamp.x * highlight);
        rgb = exterior * (1.0 - composited.a) + composited.rgb;
    }
    float bias = rimStyle.x * highlight;
    vec3 lit = bias < 0.0 ? (rgb * exp(2.0 * bias)) : (vec3(1.0) - (vec3(1.0) - rgb) * exp(-2.0 * bias));
    float extension = rimStyle.y * highlight;
    float litAlpha = composited.a + (1.0 - composited.a) * extension;
    return vec4(lit - (1.0 - litAlpha) * backdrop, litAlpha);
}

// ---- SDFEffect.glsl: the opposed key and fill lights of UiUi's second layer -

float evaluateHighlightLobe(float depth, float aaWidth, vec2 normal, vec2 direction, vec3 light, float curvature, bool usesStepCurvature) {
    if (depth <= -aaWidth || light.x <= 1e-4)
        return 0.0;
    float t = saturate(depth / light.x);
    // At 1.5x a pixel centre lies exactly one light height deep. The margin puts it past
    // the step on every side of the card, where the last bit would decide otherwise.
    float radial = usesStepCurvature ? mix((t < 0.999) ? 1.0 : 0.0, 1.0 - t, curvature) : (1.0 - t);
    float edgeEnvelope = saturate(depth / aaWidth + 0.5) * saturate((light.x - depth) / aaWidth + 0.5);
    float angular = saturate((dot(direction, normal) - light.y) / max(1.0 - light.y, 1e-4));
    float lobe = radial * edgeEnvelope * angular;
    return lobe / max((1.0 - lobe) * light.z + 1.0, 1e-4);
}

float evaluateKeyFillHighlight(float depth, float aaWidth, vec2 normal, float lit) {
    if (depth <= -aaWidth || depth >= max(keyLight.x, diffuseLight.x) + aaWidth * 0.5)
        return 0.0;
    if (catchlight.x > 0.0) {
        return lit * saturate(evaluateHighlightLobe(depth, aaWidth, normal, normal, keyLight.xyz, keyLight.w, true)
                            + evaluateHighlightLobe(depth, aaWidth, normal, normal, diffuseLight.xyz, keyLight.w, false));
    }
    vec2 key = directions.zw;
    return saturate(evaluateHighlightLobe(depth, aaWidth, normal, key, keyLight.xyz, keyLight.w, true)
                  + evaluateHighlightLobe(depth, aaWidth, normal, -key, keyLight.xyz, keyLight.w, true)
                  + evaluateHighlightLobe(depth, aaWidth, normal, key, diffuseLight.xyz, keyLight.w, false)
                  + evaluateHighlightLobe(depth, aaWidth, normal, -key, diffuseLight.xyz, keyLight.w, false));
}

// highlightVibrancy: luminance gain 0.912, chroma gain 1.1765, bias 0.147, limited to white.
vec4 applyHighlightVibrancy(vec4 color, float highlight) {
    if (highlight <= 0.0)
        return color;
    vec3 lifted = 1.1765 * color.rgb + (0.912 - 1.1765) * dot(color.rgb, kRec709Luma) + 0.147 * color.a;
    return vec4(mix(color.rgb, clamp(lifted, vec3(0.0), vec3(color.a)), highlight), color.a);
}

// ---- the bevel catchlight: ours, not IPR's ---------------------------------

// How much of the light above `spot` reaches the point q of the outline: 1 at the nearest one.
// It depends on where q is and never on the way the outline faces there. A normal turns by 90
// degrees within a few points of a corner, and any term of it cuts the light off or leaves a
// dark notch on the flank. A distance cannot change faster than one walks along the outline.
float pointLight(vec2 q) {
    float rise = min(spot.w, 240.0) + spot.z;
    vec2 d = spot.xy - q;
    float near = rise * rise / (rise * rise + max(dot(d, d) - spot.w * spot.w, 0.0));
    return near * near * (1.0 - smoothstep(16.0, 200.0, spot.w)); // nothing is left for a far pointer
}

// White over the bevel, brighter the nearer the light. A crisp core
// and a sheen that ends 3.5 px deep, 1.5 px (UiUi's one point) wide at half height.
vec4 applyBevelCatchlight(vec4 color, float dist, float coverage, float lit, float along) {
    float depth = -dist * frame.w / catchlight.w;
    if (depth > 16.0 || catchlight.x <= 0.0)
        return color;

    float fade = 1.0 - saturate(depth / 16.0); // long and without an end: a narrow one reads as a second border
    float behind = smoothstep(1.2, 3.5, depth) * fade * fade;
    float ink = contour.w * behind * lit * coverage;
    color = vec4(color.rgb * (1.0 - ink), color.a + (1.0 - color.a) * ink);

    // White on white paper does not show, so there the light splits: blue on one side of the
    // pointer, pink on the other. Only near it, a far one leaves no color.
    if (contour.z > 0.0) {
        vec3 tint = mix(vec3(0.36, 0.70, 1.0), vec3(1.0, 0.50, 0.74), smoothstep(-55.0, 55.0, along));
        float band = smoothstep(0.6, 2.0, depth) * (1.0 - smoothstep(2.0, 8.0, depth));
        float close = 1.0 - smoothstep(16.0, 180.0, spot.w);
        color = mix(color, vec4(tint, 1.0), contour.z * lit * band * close * coverage);
    }

    float core = 1.0 - smoothstep(0.8, 2.1, depth);
    float sheen = 1.0 - smoothstep(0.0, 3.5, depth);
    float gleam = (0.7 * core + 0.3 * sheen) * mix(catchlight.y, catchlight.x, lit);
    // The light carries some of the color it leaves the glass with. Gray stays white.
    vec3 hue = (color.rgb + 0.1) / (max(color.r, max(color.g, color.b)) + 0.1);
    return mix(color, vec4(mix(vec3(1.0), hue, 0.4), 1.0), gleam * coverage);
}

#if LG_CUT
// What Hyprland leaves of a pixel at the edge of a window, by its own rounding.glsl: the same for the glass and for
// the picture that is drawn over it.
float windowCoverage(vec2 p) {
    vec2 q = abs(p - windowBox.xy) - windowBox.zw;
    if (max(q.x, q.y) >= 0.0)
        return 0.0;
    q += windowCut.x + 0.5 / windowBox.zw;
    if (q.x + q.y <= windowCut.x)
        return 1.0;
    const float soft = 3.1415926535897932 / 5.34665792551;
    vec2 n = max(q, vec2(0.0)) / max(max(q.x, q.y), kEps);
    float dist = max(q.x, q.y) * pow(pow(n.x, windowCut.y) + pow(n.y, windowCut.y), 1.0 / windowCut.y);
    return 1.0 - smoothstep(0.0, 1.0, (dist - windowCut.x + soft) / (2.0 * soft));
}
vec4 cutToWindow(vec4 color, float left) { return vec4(color.rgb * windowCut.z, color.a) * left; }
#endif

void main() {
    vec2 p = gl_FragCoord.xy - frame.xy;
#if LG_CUT
    float left = windowCoverage(p);
    if (left <= 0.0)
        discard;
#endif
    vec2 v = p - shape0.xy;
    vec2 halfSize = shape0.zw;
    float r = cornerRadius(v);
#if LG_POWER == 3
    vec2 q = abs(v) - halfSize + kContE * r;
    vec2 grad;
    float dPx = contDistanceGrad(v, halfSize, r, grad);
#else
    vec2 q = abs(v) - halfSize + r;
    vec2 grad = q.x > q.y ? vec2(1.0, 0.0) : vec2(0.0, 1.0);
    float dPx = max(q.x, q.y) - r;
    if (min(q.x, q.y) > 0.0) {
        dPx = lpNorm(q, grad) - r;
        float slope = inversesqrt(max(dot(grad, grad), 0.25));
        dPx *= slope;
        grad = normalize(grad);
    }
#endif
    grad *= vec2(v.x >= 0.0 ? 1.0 : -1.0, v.y >= 0.0 ? 1.0 : -1.0);

    float dist = dPx / frame.w;
    float depth = -dist;
    // Isotropic 1-pixel AA width: avoids the +41% L1 thickening/dimming kink on curves.
    float fw = 1.0 / frame.w;
    vec2 invFineTex = aux.zw;
    vec2 sourceUV = (sourceMap.xy + p * sourceMap.zw) * invFineTex;

    float lightReach = max(catchlight.x > 0.0 ? 16.0 * catchlight.w / frame.w : 0.0,
                           max(max(keyLight.x, diffuseLight.x), max(0.0, rimGeometry.x + rimGeometry.y)) + 0.5 * fw);
    float ringReach = 0.0;
    bool ringFree = rimStyle.z <= 0.0;
    if (!ringFree) {
        float ringShift = max(abs(ringGeometry.x), abs(ringGeometry.y));
        ringReach = 2.8284272 * max(ringGeometry.w, kEps) + max(ringGeometry.z, 0.0) + ringShift;
        ringFree = depth > ringReach && max(q.x, q.y) <= -ringShift * frame.w;
    }

    float coverage = depth >= 0.5 * fw ? 1.0 : saturate(depth / fw + 0.5);
#if LG_CUT
    if (min(q.x, q.y) > 0.0 && windowCorner(v))
        coverage = 1.0; // the window ends here, and that is cut off below
#endif
    bool flatInterior = depth > lightReach && ringFree;

    // Evaluate face layer once (shared between interior fast path and bevel/rim path).
    vec3 face = vec3(0.0);
    bool haveNormal = false;
    vec2 normal = grad;
    vec2 uvAxis = vec2(0.0);
    if (coverage > 0.0) {
        float innerShift = bevelDisplacement(depth, 0.0, refraction.x, refraction.y);
        float amp = bevelDisplacement(depth, dispersion.z, dispersion.x, dispersion.y);
        float lod = blurSigmaToLod(evaluateLayeredBlurSigma(dist));
        vec2 refractedUV = sourceUV;
        if (innerShift != 0.0 || amp != 0.0) {
            normal = ovalizeNormal(v, grad);
            uvAxis = projectNormalToUV(normal, invFineTex);
            haveNormal = true;
            refractedUV = sourceUV + innerShift * uvAxis;
            if (amp != 0.0) {
                vec2 tangent = vec2(-normal.y, normal.x);
                vec2 dispAxis = projectNormalToUV(tangent * directions.x + normal * directions.y, invFineTex);
                face = sampleSpectralDispersion(refractedUV, amp * dispAxis, lod);
            } else {
                face = sampleBackdrop(refractedUV, lod);
            }
        } else {
            face = sampleBackdrop(sourceUV, lod);
        }

        float darken = blurFill.y;
        float lighten = blurFill.z;
        if (darken + lighten + blurFill.w > 0.0) {
            // Bent like the face, and at the outline as sharp as it: one picture that only grows softer. A second,
            // straight one below it would show where the lens ends.
            float fillLod;
            if (depth >= fillRamp.y) {
                fillLod = aux.x;
            } else {
                float deep = saturate(depth / fillRamp.y);
                deep = deep * deep * deep * (deep * (deep * 6.0 - 15.0) + 10.0);
                fillLod = blurSigmaToLod(mix(fillRamp.x, blurFill.x, deep));
            }
            vec3 fillRGB = sampleBackdrop(refractedUV, fillLod);
            vec3 blended = lighten * max(face, fillRGB) + darken * min(face, fillRGB) + (1.0 - darken - lighten) * face;
            face = mix(blended, fillRGB, blurFill.w);
        }

        if (!flatInterior && outerAndBlur.z > 0.0) {
            float mixFactor = hermiteRamp(dist, outerAndBlur.x, outerAndBlur.y);
            if (mixFactor > 0.0) {
                if (!haveNormal) {
                    normal = ovalizeNormal(v, grad);
                    uvAxis = projectNormalToUV(normal, invFineTex);
                    haveNormal = true;
                }
                float outerShift = bevelDisplacement(depth, 0.0, refraction.z, refraction.w);
                float outerSigma = evaluateLayeredBlurSigma(dist + outerShift);
                vec3 outerSample = sampleBackdrop(sourceUV + outerShift * uvAxis, blurSigmaToLod(outerSigma));
                face = mix(face, outerSample, outerAndBlur.z * mixFactor);
            }
        }

        face = mix(face, applyFaceTransfer(face), faceAndClamp.x);

        if (bleedParams.w > 0.0) {
            float band = hermiteRamp(dist, bleedBand.x, bleedBand.y);
            if (band > 0.0) {
                float bleedShift = bevelDisplacement(depth, 0.0, bleedParams.x, bleedParams.y);
                vec2 bleedUV = sourceUV;
                if (bleedShift != 0.0) {
                    if (!haveNormal) {
                        normal = ovalizeNormal(v, grad);
                        uvAxis = projectNormalToUV(normal, invFineTex);
                        haveNormal = true;
                    }
                    bleedUV = sourceUV + bleedShift * uvAxis;
                }
                vec3 bleedSrc = sampleBackdrop(bleedUV, aux.y);
                vec3 bleedRGB = applyColorMatrix3x4(bleedSrc, bleedMatrix0, bleedMatrix1, bleedMatrix2);
                float luma = saturate(dot(face, kRec709Luma));
                float tone = bleedBand.z >= 1.0 ? luma : bleedBand.z <= 0.0 ? (1.0 - luma) : mix(1.0 - luma, luma, bleedBand.z);
                face = mix(face, bleedRGB, band * (tone * tone * tone) * bleedParams.w);
            }
        }

        if (flatInterior) {
            vec4 outColor = shape1.z * clamp(vec4(face, 1.0), 0.0, 1.0);
#if LG_CUT
            outColor = cutToWindow(outColor, left);
#endif
            fragColor = outColor;
            mirrorColor = outColor;
            return;
        }
    }

    if (!haveNormal)
        normal = ovalizeNormal(v, grad);

    float lit = 0.0, along = 0.0;
    if (catchlight.x > 0.0 && depth <= lightReach && spot.w < 200.0) {
        vec2 at = v / frame.w;
        lit = pointLight(at);
        if (contour.z > 0.0 && spot.w < 180.0) {
            vec2 halfPt = halfSize / frame.w;
            // From the point of the card nearest to the light: seen from the light itself the
            // turn of a corner would sweep over all of the tint at once.
            along = dot(at - clamp(spot.xy, -halfPt, halfPt), vec2(-grad.y, grad.x));
        }
    }

    float highlight = evaluateRimHighlight(dist, fw, coverage, normal, lit);
    float ring = ringFree ? 0.0 : evaluateRingShadow(v, coverage);
    vec4 color = vec4(0.0);
    float shadow = evaluateDropShadow(v, coverage);
    if (coverage > 0.0 || highlight >= kEps || ring >= kEps || shadow >= kEps) {
        color = vec4(face, 1.0) * coverage + vec4(0.0, 0.0, 0.0, shadow * (1.0 - coverage));
        color = color * (1.0 - ring) + vec4(0.0, 0.0, 0.0, ring);
        if (highlight > kEps)
            color = applyRimLighting(color, highlight, sourceUV);
        color = applyHighlightVibrancy(color, evaluateKeyFillHighlight(depth, fw, normal, lit));
    }
    color = applyBevelCatchlight(color, dist, coverage, lit, along);
    fragColor = shape1.z * clamp(color, 0.0, 1.0);
#if LG_CUT
    fragColor = cutToWindow(fragColor, left);
#endif
    mirrorColor = fragColor;
}
)";

// Slim shader for the flat interior rectangle of a card (strictly deeper than bevel,
// dispersion, outer refraction, ring shadow, key/fill highlights, and catchlight).
// Keeps register pressure low for high Intel Xe3 EU occupancy while producing identical
// results to `finish`.
inline constexpr char interior[] = R"(
precision highp float;
uniform sampler2D fineLevel;
uniform sampler2D coarseLevel;
uniform highp vec2 extent;
uniform vec4 u[31];
uniform vec4 aux; // fillLod, bleedLod, invHalfTex.x, invHalfTex.y
#define frame         u[0]
#define shape0        u[1]
#define shape1        u[2]
#define sourceMap     u[3]
#define outerAndBlur  u[5]
#define blurDistances u[6]
#define blurWidths    u[7]
#define blurFill      u[8]
#define faceMatrix0   u[9]
#define faceMatrix1   u[10]
#define faceMatrix2   u[11]
#define faceAndClamp  u[12]
#define bleedMatrix0  u[13]
#define bleedMatrix1  u[14]
#define bleedMatrix2  u[15]
#define bleedParams   u[16]
#define bleedBand     u[17]
layout(location = 0) out vec4 fragColor;
layout(location = 1) out vec4 mirrorColor;

const float kEps = 1e-6;
const vec3 kRec709Luma = vec3(0.2126, 0.7152, 0.0722);

float saturate(float v) { return clamp(v, 0.0, 1.0); }

float blurSigmaToLod(float sigma) {
#if LG_COARSE_ONLY
    return 0.5 * log2(0.25 * faceAndClamp.z + (3.0 / 11.0) * sigma * sigma);
#else
    if (sigma <= 0.0)
        return max(0.0, 0.5 * log2(faceAndClamp.z));
    return 0.5 * log2(max(1.0, faceAndClamp.z + (12.0 / 11.0) * sigma * sigma));
#endif
}

float evaluateLayeredBlurSigma(float d) {
    vec4 dists = blurDistances, widths = blurWidths;
    float w = widths.x;
    if (d > dists.x) {
        if (d < dists.y) {
            float span = dists.y - dists.x;
            w = span > kEps ? mix(widths.x, widths.y, (d - dists.x) / span) : widths.y;
        } else if (d < dists.z) {
            float span = dists.z - dists.y;
            w = span > kEps ? mix(widths.y, widths.z, (d - dists.y) / span) : widths.z;
        } else if (d < dists.w) {
            float span = dists.w - dists.z;
            w = span > kEps ? mix(widths.z, widths.w, (d - dists.z) / span) : widths.w;
        } else {
            w = widths.w;
        }
    }
    return outerAndBlur.w * w;
}

vec3 sampleBackdrop(vec2 uv, float lod) {
#if LG_COARSE_ONLY
    return textureLod(coarseLevel, uv, lod).rgb;
#else
    if (frame.z < 0.0)
        return vec3(faceAndClamp.w);
    if (lod >= 1.0)
        return textureLod(coarseLevel, uv, lod - 1.0).rgb;
    vec3 fine = textureLod(fineLevel, uv, 0.0).rgb;
    return lod > 0.0 ? mix(fine, textureLod(coarseLevel, uv, 0.0).rgb, lod) : fine;
#endif
}

vec3 applyColorMatrix3x4(vec3 rgb, vec4 row0, vec4 row1, vec4 row2) {
    return vec3(dot(rgb, row0.xyz), dot(rgb, row1.xyz), dot(rgb, row2.xyz)) + vec3(row0.w, row1.w, row2.w);
}

float hermiteRamp(float x, float edge0, float edge1) {
    float span = edge1 - edge0;
    if (abs(span) < kEps)
        return x >= edge0 ? 1.0 : 0.0;
    float t = saturate((x - edge0) / span);
    return t * t * (3.0 - 2.0 * t);
}

void main() {
    vec2 p = gl_FragCoord.xy - frame.xy;
    vec2 v = p - shape0.xy;
    vec2 halfSize = shape0.zw;
    vec2 q = abs(v) - halfSize;
    bool useX = q.x > q.y;
    float dist = (useX ? q.x : q.y) / frame.w;
    float depth = -dist;
    vec2 sourceUV = (sourceMap.xy + p * sourceMap.zw) * aux.zw;

    float lod = blurSigmaToLod(evaluateLayeredBlurSigma(dist));
    vec3 face = sampleBackdrop(sourceUV, lod);

#if !LG_PLAIN_INTERIOR
    float darken = blurFill.y;
    float lighten = blurFill.z;
    if (darken + lighten + blurFill.w > 0.0) {
        vec3 fillRGB = sampleBackdrop(sourceUV, aux.x);
        vec3 blended = lighten * max(face, fillRGB) + darken * min(face, fillRGB) + (1.0 - darken - lighten) * face;
        face = mix(blended, fillRGB, blurFill.w);
    }
#endif

    if (faceAndClamp.x > 0.0) {
        vec3 rolled = face;
        if (faceAndClamp.y < 0.9999) {
            float luma = max(dot(face, kRec709Luma), 0.0);
            rolled *= faceAndClamp.y / max(faceAndClamp.y + (1.0 - faceAndClamp.y) * luma, kEps);
        }
        vec3 transferred = applyColorMatrix3x4(rolled, faceMatrix0, faceMatrix1, faceMatrix2);
        face = mix(face, transferred, faceAndClamp.x);
    }

#if !LG_PLAIN_INTERIOR
    if (bleedParams.w > 0.0) {
        float band = hermiteRamp(dist, bleedBand.x, bleedBand.y);
        if (band > 0.0) {
            vec2 bleedUV = sourceUV;
            if (bleedParams.x != 0.0 && depth < bleedParams.y && bleedParams.y > 0.0) {
                float t = saturate(depth / bleedParams.y);
                float bleedShift = bleedParams.x * (1.0 - sqrt(max(0.0, t * (2.0 - t))));
                vec2 grad = useX ? vec2(v.x >= 0.0 ? 1.0 : -1.0, 0.0) : vec2(0.0, v.y >= 0.0 ? 1.0 : -1.0);
                vec2 normal = grad;
                if (shape1.w > 0.0) {
                    vec2 ellipse = vec2(v.x, halfSize.x * v.y / max(halfSize.y, kEps));
                    float squared = dot(ellipse, ellipse);
                    vec2 mixed = mix(grad, squared > 0.0 ? ellipse * inversesqrt(squared) : grad, shape1.w);
                    float mixedSquared = dot(mixed, mixed);
                    normal = mixedSquared > kEps ? mixed * inversesqrt(mixedSquared) : grad;
                }
                bleedUV = sourceUV + bleedShift * (normal * (frame.w * sourceMap.zw * aux.zw));
            }
            vec3 bleedSrc = sampleBackdrop(bleedUV, aux.y);
            vec3 bleedRGB = applyColorMatrix3x4(bleedSrc, bleedMatrix0, bleedMatrix1, bleedMatrix2);
            float luma = saturate(dot(face, kRec709Luma));
            float tone = bleedBand.z >= 1.0 ? luma : bleedBand.z <= 0.0 ? (1.0 - luma) : mix(1.0 - luma, luma, bleedBand.z);
            face = mix(face, bleedRGB, band * (tone * tone * tone) * bleedParams.w);
        }
    }
#endif

    vec4 outColor = shape1.z * clamp(vec4(face, 1.0), 0.0, 1.0);
    fragColor = outColor;
    mirrorColor = outColor;
}
)";

// ---- window accents ------------------------------------------------------

// What the bar of an opaque application is made of: two flat colors, looked up in its own picture once for each
// corner of a quad. Seven places along each of two bands, and at each of them the calmest of three. The color most
// of them agree on is the band's. A tab, a label or an icon under some of them does not change that.
// Shared by both programs below. The quads differ, the uniforms are the same.
inline constexpr char accentVertex[] = R"(
precision highp float;
precision highp int;
uniform highp vec4 rect;   // pixels in the target
uniform highp vec2 extent; // target size
uniform highp vec4 a[9];
uniform highp sampler2D source; // the picture of the window
#define card      a[0] // center and half extents px
#define shape     a[1] // corner radius px, corner power, tolerance, strength
#define content   a[2] // the box px that the picture fills
#define uvBox     a[3] // and its corners in the picture
#define style     a[6] // 1 or 2: the strip runs down the left or right side, 1: no alpha in the picture, unused, points in px
flat out vec4 band0; // a: 1 when it is a background at all
flat out vec4 band1;
#if !LG_ACCENT_TONE
flat out vec4 band2;
flat out vec3 bandInv; // 1/dot(v01,v01), 1/dot(v12,v12), 1/apart(band0,band2)
#endif

const vec3 kRec709Luma = vec3(0.2126, 0.7152, 0.0722);

vec3 at(vec2 px, vec2 uvScale) {
    vec4 c = textureLod(source, uvBox.xy + uvScale * (px - content.xy), 0.0);
    return style.y > 0.5 ? c.rgb : c.rgb / max(c.a, 1.0 / 255.0);
}
float apart2(vec3 p, vec3 q) {
    vec3 d = p - q;
    return dot(kRec709Luma, d * d);
}
float apart(vec3 p, vec3 q) {
    return sqrt(apart2(p, q));
}

vec4 band(float across, bool side, vec2 lo, vec2 size, vec2 stepVec, vec2 uvScale) {
    const float places[7] = float[7](0.03, 0.17, 0.34, 0.5, 0.67, 0.84, 0.97);
    vec3 color[7];
    float calm[7];
    vec2 loClamp = lo + 3.0, hiClamp = lo + size - 3.0;
    for (int i = 0; i < 7; ++i) {
        calm[i] = 9.0;
        float along = places[i];
        vec2 baseP = floor(lo + size * (side ? vec2(across, along) : vec2(along, across))) + 0.5;
        for (int k = -1; k <= 1; ++k) {
            vec2 p = clamp(baseP + stepVec * float(k), loClamp, hiClamp);
            vec3 c = at(p, uvScale);
            float g2 = max(max(apart2(c, at(p + vec2(2.0, 0.0), uvScale)), apart2(c, at(p - vec2(2.0, 0.0), uvScale))),
                           max(apart2(c, at(p + vec2(0.0, 2.0), uvScale)), apart2(c, at(p - vec2(0.0, 2.0), uvScale))));
            float g = sqrt(g2);
            if (g < calm[i] - 0.004) {
                calm[i] = g;
                color[i] = c;
            }
        }
    }
    float costs[7];
    for (int i = 0; i < 7; ++i)
        costs[i] = 6.0 * calm[i];
    for (int i = 0; i < 6; ++i) {
        for (int j = i + 1; j < 7; ++j) {
            float d = min(apart(color[i], color[j]), 0.25);
            costs[i] += d;
            costs[j] += d;
        }
    }
    float best = 1e9;
    int winner = 0;
    for (int i = 0; i < 7; ++i) {
        if (costs[i] < best - 1e-4) {
            best = costs[i];
            winner = i;
        }
    }
    float thresh = 0.7 * shape.z;
    float thresh2 = thresh * thresh;
    int agree = 0;
    for (int j = 0; j < 7; ++j)
        agree += apart2(color[winner], color[j]) < thresh2 ? 1 : 0;
    return vec4(color[winner], agree >= 4 && calm[winner] < 0.03 ? 1.0 : 0.0);
}

void main() {
    highp vec2 corner = vec2(float(gl_VertexID & 1), float(gl_VertexID >> 1));
    gl_Position = vec4(mix(rect.xy, rect.zw, corner) / extent * 2.0 - 1.0, 0.0, 1.0);
    bool side = style.x > 0.5;
    vec2 lo = card.xy - card.zw, size = 2.0 * card.zw;
    vec2 stepVec = (side ? vec2(0.0, 1.0) : vec2(1.0, 0.0)) * floor(5.0 * style.w);
    vec2 uvScale = (uvBox.zw - uvBox.xy) / content.zw;
#if LG_ACCENT_TONE
    float pos[2];
    int count;
    if (!side) {
        pos[0] = 0.15; pos[1] = 0.965;
        count = 2;
    } else {
        pos[0] = style.x > 1.5 ? 0.95 : 0.04;
        count = 1;
    }
    vec4 res[2];
    res[1] = vec4(0.0);
    for (int b = 0; b < count; ++b)
        res[b] = band(pos[b], side, lo, size, stepVec, uvScale);
    band0 = res[0];
    band1 = res[1];
#else
    float pos[3];
    int count;
    // A browser's bar has its tabs on top, the toolbar as a thin seam below the address, and the address field in it.
    // A sidebar has its color along the edge of the window. Where the inner margin has another one the strip is wider than
    // the sidebar is right now, and that is the content: it is told apart, not turned into glass.
    if (!side) {
        pos[0] = 0.15; pos[1] = 0.965; pos[2] = 0.78;
        count = 3;
    } else {
        pos[0] = style.x > 1.5 ? 0.95 : 0.04;
        pos[1] = style.x > 1.5 ? 0.04 : 0.95;
        count = 2;
    }
    vec4 res[3];
    for (int b = 0; b < count; ++b)
        res[b] = band(pos[b], side, lo, size, stepVec, uvScale);
    band0 = res[0];
    if (!side) {
        band1 = res[1];
        band2 = res[2];
    } else {
        band1 = vec4(0.0);
        band2 = apart2(res[0].rgb, res[1].rgb) < 0.012 * 0.012 ? vec4(0.0) : res[1];
    }
    vec3 v01 = band1.rgb - band0.rgb;
    vec3 v12 = band2.rgb - band1.rgb;
    bandInv = vec3(1.0 / max(dot(v01, v01), 1e-5),
                   1.0 / max(dot(v12, v12), 1e-5),
                   side && band2.a > 0.5 ? 1.0 / apart(band0.rgb, band2.rgb) : 0.0);
#endif
}
)";

// The color of the bar itself, for the readback. The application chose its ink for it, so its glass must be as light or dark.
inline constexpr char accentTone[] = R"(
precision highp float;
flat in vec4 band0;
flat in vec4 band1;
layout(location = 0) out vec4 fragColor;
void main() {
    float sum = band0.a + band1.a;
    fragColor = vec4(sum > 0.0 ? (band0.rgb * band0.a + band1.rgb * band1.a) / sum : band0.rgb, 1.0);
}
)";

// Lies over the window it belongs to, inside one card and nowhere else. Where the window shows the flat color of its bar
// it becomes glass. Everything drawn on the bar stays the window's own: a color of its own keeps it, and so does an edge.
inline constexpr char windowAccent[] = R"(
precision highp float;
precision highp int;
uniform highp vec4 a[9];
uniform highp sampler2D source;       // the picture of the window
uniform highp sampler2D glassTexture; // the finished glass of this card, premultiplied
#define card      a[0]
#define shape     a[1]
#define content   a[2]
#define uvBox     a[3]
#define windowBox a[4] // the corners the window is cut to: corner px and size
#define cut       a[5] // their radius px and power, opacity of the window, light left by its dimming
#define style     a[6]
#define glassAt   a[7] // px where the glass begins, width of the rim px, its extra light
#define ink       a[8] // the ink on this bar is for a light one at 0 and for a dark one at 1
flat in vec4 band0;
flat in vec4 band1;
flat in vec4 band2;
flat in vec3 bandInv;
layout(location = 0) out vec4 fragColor;

const vec3 kRec709Luma = vec3(0.2126, 0.7152, 0.0722);

vec4 at(vec2 uv) {
    vec4 c = textureLod(source, uv, 0.0);
    return style.y > 0.5 ? vec4(c.rgb, 1.0) : c;
}
vec3 atRgb(vec2 uv) {
    vec4 c = textureLod(source, uv, 0.0);
    return style.y > 0.5 ? c.rgb : c.rgb / max(c.a, 1.0 / 255.0);
}
float apart(vec3 p, vec3 q) {
    vec3 d = p - q;
    return sqrt(dot(kRec709Luma, d * d));
}
// Between two flat colors of the bar, both ends included: the edge of a tab is a mixture of what it separates.
// The nearest of them, and how much of a background `c` is with it.
void between(vec3 c, vec4 p, float pLayer, vec4 q, float qLayer, vec3 v, float invVV, float tolLo, float tolHi, inout vec4 best, inout float layer) {
    float t = p.a < 0.5 ? 1.0 : q.a < 0.5 ? 0.0 : clamp(dot(c - p.rgb, v) * invVV, 0.0, 1.0);
    vec3 on = p.rgb + v * t;
    float flatness = max(p.a, q.a) * (1.0 - smoothstep(tolLo, tolHi, apart(c, on)));
    if (flatness > best.a) {
        best = vec4(on, flatness);
        layer = mix(pLayer, qLayer, t);
    }
}
// Layers keep their order: the bar is the clearest, the toolbar and the open tab lie on it, and a field in it is denser still.
vec4 background(vec3 c, vec3 v01, float invVV01, vec3 v12, float invVV12, float invApart02, float tolLo, float tolHi, out float layer) {
    vec4 best = vec4(c, 0.0);
    layer = 0.0;
    if (style.x > 0.5) {
        between(c, band0, 1.0, band1, 1.0, v01, invVV01, tolLo, tolHi, best, layer);
        if (band2.a > 0.5) // a gradient on the bar may come near the color of the content, but not to it
            best.a *= smoothstep(0.12, 0.4, apart(c, band2.rgb) * invApart02);
        return best;
    }
    between(c, band0, 1.0, band1, 0.82, v01, invVV01, tolLo, tolHi, best, layer);
    if (best.a < 0.99 && band2.a > 0.5)
        between(c, band1, 0.82, band2, 0.55, v12, invVV12, tolLo, tolHi, best, layer);
    return best;
}
// To the outline of a box with corners of the norm `power`, negative inside.
float outline(vec2 v, vec2 halfSize, float radius, float power) {
    vec2 q = abs(v) - halfSize + radius;
    if (min(q.x, q.y) <= 0.0)
        return max(q.x, q.y) - radius;
    if (power == 2.0)
        return length(q) - radius;
    if (power == 4.0) {
        vec2 q2 = q * q;
        return sqrt(sqrt(dot(q2, q2))) - radius;
    }
    float big = max(q.x, q.y);
    float small = min(q.x, q.y) / big;
    return big * pow(1.0 + pow(small, power), 1.0 / power) - radius;
}

// The ink on the bar is the application's and stays as it is, whatever lies behind the window. So dark glass keeps below
// a luminance and light glass above one, in a soft bend that leaves the hue. Primary ink has 5.5 : 1 on either.
vec3 readable(vec3 c) {
    const float darkest4 = 0.40 * 0.40 * 0.40 * 0.40;
    const float invBrightest = 1.0 / 0.095;
    vec3 cPos = max(c, vec3(0.0));
    vec3 linear = pow(cPos, vec3(2.2));
    float light = max(dot(kRec709Luma, linear), 1e-4);
    if (ink.x >= 1.0) {
        float t = light * invBrightest;
        float t2 = t * t;
        return cPos * pow(1.0 + t2 * t2, -0.25 / 2.2);
    }
    float l2 = light * light;
    float above = sqrt(sqrt(l2 * l2 + darkest4));
    vec3 onLight = pow(mix(linear, vec3(1.0), clamp((min(above, 1.0) - light) / max(1.0 - light, 1e-3), 0.0, 1.0)), vec3(1.0 / 2.2));
    if (ink.x <= 0.0)
        return onLight;
    float t = light * invBrightest;
    float t2 = t * t;
    vec3 onDark = cPos * pow(1.0 + t2 * t2, -0.25 / 2.2);
    return mix(onLight, onDark, ink.x);
}

void main() {
    vec2 px = gl_FragCoord.xy;
    vec2 v = px - card.xy;
    int corners = int(style.z), corner = (v.x > 0.0 ? 1 : 0) + (v.y > 0.0 ? 2 : 0); // as `windowCorners` of the glass
    bool windows = (corners >> corner & 1) == 1;
    float dist = outline(v, card.zw, corners > 0 && !windows ? 0.0 : shape.x, shape.y);
    if (dist >= 0.5 && !windows)
        discard;
    vec4 glass = texelFetch(glassTexture, ivec2(px - glassAt.xy), 0); // its alpha is the coverage of the card
    vec2 perPx = (uvBox.zw - uvBox.xy) / content.zw, uv = uvBox.xy + perPx * (px - content.xy);
    vec4 window = at(uv);

    // Never past the rounded corners of the window: Hyprland fades them over a good pixel.
    float inside = clamp(0.5 - outline(px - windowBox.xy - 0.5 * windowBox.zw, 0.5 * windowBox.zw, cut.x, cut.y), 0.0, 1.0);
    float rim = 1.0 - smoothstep(glassAt.z, glassAt.z + 1.0, -dist);
    // Not the light on the rim: there is no ink.
    float readMix = smoothstep(glassAt.z, glassAt.z + 3.0, -dist);
    if (readMix > 0.0)
        glass.rgb = mix(glass.rgb, readable(glass.rgb / max(glass.a, 1.0 / 255.0)) * glass.a, readMix);
    vec3 lit = min(glass.rgb + rim * glassAt.w * (vec3(glass.a) - glass.rgb), vec3(glass.a)) * cut.w;

    // own = bar + detail. The glass takes the place of the bar and the detail stays, so not even a faint line is lost.
    vec3 own = style.y > 0.5 ? window.rgb : window.rgb / max(window.a, 1.0 / 255.0);
    vec3 v01 = band1.rgb - band0.rgb;
    vec3 v12 = band2.rgb - band1.rgb;
    float invVV01 = bandInv.x, invVV12 = bandInv.y, invApart02 = bandInv.z;
    float tolLo = 0.55 * shape.z, tolHi = 1.45 * shape.z;
    float layer;
    vec4 bar = background(own, v01, invVV01, v12, invVV12, invApart02, tolLo, tolHi, layer);
    float mask = bar.a * layer;
    vec3 detail = own - bar.rgb;

    // At an edge the pixel is part ink and part bar, as antialiasing left it. Only its part of the bar turns into glass:
    // without this every letter would keep an outline of the old color.
    if (bar.a < 0.99) {
        vec2 texel = 1.0 / vec2(textureSize(source, 0));
        const vec2 around[8] = vec2[8](vec2(1.0, 0.0), vec2(-1.0, 0.0), vec2(0.0, 1.0), vec2(0.0, -1.0),
                                       vec2(2.0, 0.0), vec2(-2.0, 0.0), vec2(0.0, 2.0), vec2(0.0, -2.0));
        vec3 seen[4];
        vec4 beside = vec4(0.0);
        float besideLayer = 0.0;
        for (int i = 0; i < 8; ++i) {
            vec3 rgb = atRgb(uv + around[i] * texel);
            if (i < 4)
                seen[i] = rgb;
            float l;
            vec4 b = background(rgb, v01, invVV01, v12, invVV12, invApart02, tolLo, tolHi, l);
            if (b.a > beside.a) {
                beside = b;
                besideLayer = l;
            }
        }
        if (beside.a > 0.0) {
            vec3 dv = own - beside.rgb;
            float far = dot(dv, dv);
            for (int i = 0; i < 4; ++i) {
                vec3 w = seen[i] - beside.rgb;
                float dw = dot(w, w);
                if (dw > far) {
                    dv = w;
                    far = dw;
                }
            }
            float inked = clamp(dot(own - beside.rgb, dv) / max(far, 1e-5), 0.0, 1.0);
            float part = (1.0 - inked) * beside.a * besideLayer * (1.0 - smoothstep(0.04, 0.12, apart(own - beside.rgb, inked * dv)));
            if (part > mask) {
                mask = part;
                detail = own - beside.rgb;
            }
        }
    }
    mask *= mix(shape.w, 1.0, rim) * window.a * inside * cut.z;
    fragColor = vec4(max(lit + detail * glass.a * cut.w, vec3(0.0)), glass.a) * mask;
}
)";

} // namespace lumen::glass::shaders
