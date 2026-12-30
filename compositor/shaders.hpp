#pragma once

// ESSL 3.20. The glass is IPR's Glass.glsl with UiUi's highlight layer, ported 1:1
// (MIT, ktiays, see LICENSE.uiui-ipr), and our bevel catchlight on top. Function and parameter names are IPR's.
// D1 captures the half level, D2 builds the quarter level and its mips, F finishes.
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

// Display values throughout, as in IPR. LG_CAPTURE 1: the half level from the work
// buffer, mirrored at the edge of the readable window. LG_CAPTURE 0: IPR's 9-tap
// binomial step [1/4 1/2 1/4] x [1/4 1/2 1/4] of 2x2 boxes, from any level to the next.
inline constexpr char down[] = R"(
precision highp float;
uniform sampler2D source;
uniform highp vec2 extent; // the target, also read by the vertex stage
uniform vec4 window;       // readable source texels, capture only
uniform vec2 origin;       // source texel at the target's first corner, capture only
layout(location = 0) out vec4 fragColor;

#if LG_CAPTURE
vec3 tap(vec2 p) {
    vec2 lo = window.xy + 0.5, hi = window.zw - 0.5;
    p = mix(p, 2.0 * lo - p, lessThan(p, lo));
    p = mix(p, 2.0 * hi - p, greaterThan(p, hi));
    p = clamp(p, lo, hi);
    return clamp(textureLod(source, p / vec2(textureSize(source, 0)), 0.0).rgb, 0.0, 1.0);
}
void main() {
    vec2 p = origin + 2.0 * gl_FragCoord.xy;
    fragColor = vec4(0.125 * (4.0 * tap(p) + tap(p + vec2(-1.0, -1.0)) + tap(p + vec2(1.0, -1.0))
                            + tap(p + vec2(-1.0, 1.0)) + tap(p + vec2(1.0, 1.0))), 1.0);
}
#else
vec3 tap(vec2 uv) { return textureLod(source, uv, 0.0).rgb; } // LOD 0 is the source's base level
void main() {
    vec2 s = 1.0 / extent, uv = gl_FragCoord.xy * s;
    vec3 cardinal = tap(uv - vec2(s.x, 0.0)) + tap(uv + vec2(s.x, 0.0)) + tap(uv - vec2(0.0, s.y)) + tap(uv + vec2(0.0, s.y));
    vec3 diagonal = tap(uv - s) + tap(uv + vec2(-s.x, s.y)) + tap(uv + vec2(s.x, -s.y)) + tap(uv + s);
    fragColor = vec4(0.25 * tap(uv) + 0.125 * cardinal + 0.0625 * diagonal, 1.0);
}
#endif
)";

// LG_POWER 2, 4 or 0 (any): the corner norm of the card.
inline constexpr char finish[] = R"(
precision highp float;
uniform sampler2D halfLevel;
uniform sampler2D quarterLevel; // with mips
uniform highp vec2 extent;      // the monitor, also read by the vertex stage
uniform vec4 u[29];
// Lengths are points unless a name says px. Distances are negative inside.
#define frame         u[0]  // paint origin px, backdrop (-1 = opaque plate), px per point
#define shape0        u[1]  // center and half extents px, relative to the paint origin
#define shape1        u[2]  // radius px, corner power, opacity, gradient ovalization
#define sourceMap     u[3]  // half-level texels: offset, per px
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
#define bleedBand     u[17] // band start, end, darken blend
#define dispersion    u[18] // amount, height, offset
#define directions    u[19] // dispersion cos, sin, light x, y
#define rimGeometry   u[20] // height, offset, cos spread, amount
#define rimStyle      u[21] // color bias, exterior extension, ring opacity, ring interior mask
#define ringGeometry  u[22] // offset x, y, stroke width, blur radius
#define keyLight      u[23] // height, cos spread, bias, curvature
#define diffuseLight  u[24] // height, cos spread, bias
#define catchlight    u[25] // white toward the light, across, beside, px per bevel unit
#define contour       u[26] // dark lip toward the light, across, tint around the light, shade behind the gleam
#define spot          u[27] // light from the center, its height, its distance to the outline
#define vibrance      u[28] // light glass: backdrop saturation
layout(location = 0) out vec4 fragColor;
layout(location = 1) out vec4 mirrorColor; // discarded without an attachment

const float kEps = 1e-6;
const float kInverseSqrt2 = 0.70710678;
const vec3 kRec709Luma = vec3(0.2126, 0.7152, 0.0722);

float saturate(float v) { return clamp(v, 0.0, 1.0); }

// ---- field ----------------------------------------------------------------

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

struct Field {
    float distance;
    vec2 gradient; // of the distance, unit length
    vec2 normal;   // the gradient leaned toward the ellipse of a large card
};

// sdfElementTexel(). The corner is the one the client clips to, so that glass and
// foreground share an outline, in place of IPR's continuous corner.
Field element(vec2 px) {
    vec2 halfSize = shape0.zw;
    float r = min(shape1.x, min(halfSize.x, halfSize.y));
    vec2 q = abs(px) - halfSize + r;
    vec2 grad = q.x > q.y ? vec2(1.0, 0.0) : vec2(0.0, 1.0);
    float d = max(q.x, q.y) - r;
    if (min(q.x, q.y) > 0.0) {
        d = lpNorm(q, grad) - r;
        float slope = inversesqrt(max(dot(grad, grad), 0.25));
        d *= slope;
        grad = normalize(grad);
    }
    grad *= vec2(px.x >= 0.0 ? 1.0 : -1.0, px.y >= 0.0 ? 1.0 : -1.0);
    vec2 ellipse = vec2(px.x, halfSize.x * px.y / max(halfSize.y, kEps));
    float squared = dot(ellipse, ellipse);
    vec2 mixed = mix(grad, squared > 0.0 ? ellipse * inversesqrt(squared) : grad, shape1.w);
    float mixedSquared = dot(mixed, mixed);
    return Field(d / frame.w, grad, mixedSquared > kEps ? mixed * inversesqrt(mixedSquared) : grad);
}

// ---- Common.glsl ----------------------------------------------------------

float complementaryErrorApprox(float x) {
    float ax = abs(x);
    float t = 1.0 / (1.0 + 0.3275911 * ax);
    float poly = ((((1.061405429 * t - 1.453152027) * t + 1.421413741) * t - 0.284496736) * t + 0.254829592) * t;
    float tail = poly * exp(-ax * ax);
    return x >= 0.0 ? tail : 2.0 - tail;
}
float gaussianShadowFalloff(float z) {
    float clamped = clamp(z, -2.0, 2.0);
    float erfMag = 1.0 - complementaryErrorApprox(abs(clamped));
    return saturate(0.5 - 0.5023498 * (clamped >= 0.0 ? erfMag : -erfMag));
}

// ---- Glass.glsl -----------------------------------------------------------

struct GlassSurface {
    vec2 sourceUV;
    float ringField;
    float distance;
    float aaWidth;
    vec2 normal;
    float coverage;
    vec2 uvAxis;
    vec2 lit; // by our point light: toward it, across from it
    float along; // points along the outline from the light, clockwise
};

vec2 projectNormalToUV(vec2 normal) {
    return normal * frame.w * sourceMap.zw / vec2(textureSize(halfLevel, 0));
}

vec2 dispersionAxisUV(vec2 normal, vec2 dirCS) {
    vec2 tangent = vec2(-normal.y, normal.x);
    return projectNormalToUV(tangent * dirCS.x + normal * dirCS.y);
}

float bevelDisplacement(float depth, float offset, float amount, float height) {
    if (amount == 0.0)
        return 0.0;
    float effectiveDepth = depth - offset;
    if (height <= 0.0)
        return effectiveDepth <= 0.0 ? amount : 0.0;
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

// Sigma and LOD count from the half level. The base is IPR's 1 for a capture at half
// scale and grows with a coarser one.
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
        return textureLod(quarterLevel, uv, lod - 1.0).rgb;
    vec3 fine = textureLod(halfLevel, uv, 0.0).rgb;
    return lod > 0.0 ? mix(fine, textureLod(quarterLevel, uv, 0.0).rgb, lod) : fine;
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
    for (int i = 0; i < 5; ++i)
        accumRGB += sampleBackdrop(center + taps[i] * offset, lod) * weights[i];
    return accumRGB;
}

float evaluateRimHighlight(GlassSurface surface) {
    float height = rimGeometry.x;
    float amount = rimGeometry.w;
    if (height <= 0.0 || amount <= 0.0)
        return 0.0;
    float offset = rimGeometry.y;
    float shifted = offset + surface.distance;
    float depth = -shifted;
    float halfWidth = surface.aaWidth * 0.5;
    bool exteriorStroke = (offset < 0.0) && (abs(height + offset) < 1e-3);
    if (shifted >= halfWidth || (exteriorStroke ? (surface.coverage >= 1.0) : (depth >= height + halfWidth)))
        return 0.0;
    float invWidth = 1.0 / surface.aaWidth;
    float outerEdge = saturate(depth * invWidth + 0.5);
    float innerEdge = 1.0 - surface.coverage;
    float radial = 1.0;
    if (!exteriorStroke) {
        innerEdge = saturate((height - depth) * invWidth + 0.5);
        float t = 1.0 - saturate(depth / height);
        radial = t * t * (3.0 - 2.0 * t);
    }
    float envelope = radial * innerEdge * outerEdge;
    float cosSpread = rimGeometry.z;
    float alignment = abs(dot(directions.zw, surface.normal));
    if (catchlight.x > 0.0) // even all round, for a direction would draw a long edge at once
        alignment = mix(0.7, 1.0, max(surface.lit.x, surface.lit.y));
    float lobe = saturate((alignment - cosSpread) / max(1.0 - cosSpread, kEps));
    return envelope * pow(lobe, 1.0 + amount);
}

float evaluateRingShadow(GlassSurface surface) {
    float opacity = rimStyle.z;
    float interiorMask = rimStyle.w;
    if (opacity <= 0.0 || (surface.coverage <= 0.0 && interiorMask >= 1.0))
        return 0.0;
    float invRadius = 1.0 / max(ringGeometry.w, kEps);
    float r0 = surface.ringField * invRadius;
    float r1 = r0 + ringGeometry.z * invRadius;
    float band = saturate(gaussianShadowFalloff(r0 * kInverseSqrt2) - gaussianShadowFalloff(r1 * kInverseSqrt2));
    return opacity * band * mix(1.0, surface.coverage, interiorMask);
}

vec3 evaluateFaceLayer(GlassSurface surface) {
    if (surface.coverage <= 0.0)
        return vec3(0.0);
    float depth = -surface.distance;
    float innerShift = bevelDisplacement(depth, 0.0, refraction.x, refraction.y);
    float lod = blurSigmaToLod(evaluateLayeredBlurSigma(surface.distance + innerShift));
    vec2 refractedUV = surface.sourceUV + innerShift * surface.uvAxis;
    float amp = bevelDisplacement(depth, dispersion.z, dispersion.x, dispersion.y);
    vec3 face = sampleSpectralDispersion(refractedUV, amp * dispersionAxisUV(surface.normal, directions.xy), lod);

    float darken = blurFill.y;
    float lighten = blurFill.z;
    if (darken + lighten + blurFill.w > 0.0) {
        vec3 fillRGB = sampleBackdrop(surface.sourceUV, blurSigmaToLod(blurFill.x));
        vec3 blended = lighten * max(face, fillRGB) + darken * min(face, fillRGB) + (1.0 - darken - lighten) * face;
        face = mix(blended, fillRGB, blurFill.w);
    }

    if (outerAndBlur.z > 0.0) {
        float mixFactor = hermiteRamp(surface.distance, outerAndBlur.x, outerAndBlur.y);
        if (mixFactor > 0.0) {
            float outerShift = bevelDisplacement(depth, 0.0, refraction.z, refraction.w);
            float outerSigma = evaluateLayeredBlurSigma(surface.distance + outerShift);
            vec3 outerSample = sampleBackdrop(surface.sourceUV + outerShift * surface.uvAxis, blurSigmaToLod(outerSigma));
            face = mix(face, outerSample, outerAndBlur.z * mixFactor);
        }
    }

    if (vibrance.x > 0.0) // the white of light glass turns colors chalky
        face = clamp(mix(vec3(dot(face, kRec709Luma)), face, vibrance.x), 0.0, 1.0);
    face = mix(face, applyFaceTransfer(face), faceAndClamp.x);

    if (bleedParams.w > 0.0) {
        float band = hermiteRamp(surface.distance, bleedBand.x, bleedBand.y);
        if (band > 0.0) {
            float bleedShift = bevelDisplacement(depth, 0.0, bleedParams.x, bleedParams.y);
            vec3 bleedSrc = sampleBackdrop(surface.sourceUV + bleedShift * surface.uvAxis, blurSigmaToLod(bleedParams.z));
            vec3 bleedRGB = applyColorMatrix3x4(bleedSrc, bleedMatrix0, bleedMatrix1, bleedMatrix2);
            float luma = saturate(dot(face, kRec709Luma));
            float tone = bleedBand.z > 0.5 ? luma : (1.0 - luma);
            face = mix(face, bleedRGB, band * (tone * tone * tone) * bleedParams.w);
        }
    }
    return face;
}

vec4 applyRimLighting(vec4 composited, float highlight, GlassSurface surface) {
    vec3 rgb = composited.rgb;
    vec3 backdrop = vec3(0.0);
    if (composited.a < 1.0) {
        backdrop = sampleBackdrop(surface.sourceUV, 0.0);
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

float evaluateHighlightLobe(GlassSurface surface, vec2 direction, vec3 light, float curvature, bool usesStepCurvature) {
    float depth = -surface.distance;
    if (depth <= -surface.aaWidth || light.x <= 1e-4)
        return 0.0;
    float t = saturate(depth / light.x);
    // At 1.5x a pixel centre lies exactly one light height deep. The margin puts it past
    // the step on every side of the card, where the last bit would decide otherwise.
    float radial = usesStepCurvature ? mix((t < 0.999) ? 1.0 : 0.0, 1.0 - t, curvature) : (1.0 - t);
    float edgeEnvelope = saturate(depth / surface.aaWidth + 0.5) * saturate((light.x - depth) / surface.aaWidth + 0.5);
    float angular = saturate((dot(direction, surface.normal) - light.y) / max(1.0 - light.y, 1e-4));
    float lobe = radial * edgeEnvelope * angular;
    return lobe / max((1.0 - lobe) * light.z + 1.0, 1e-4);
}

float evaluateKeyFillHighlight(GlassSurface surface) {
    // Under our point light every edge faces it, and `near` alone says how much arrives.
    vec2 key = catchlight.x > 0.0 ? surface.normal : directions.zw;
    float near = catchlight.x > 0.0 ? max(surface.lit.x, surface.lit.y) : 1.0;
    return near * saturate(evaluateHighlightLobe(surface, key, keyLight.xyz, keyLight.w, true)
                  + evaluateHighlightLobe(surface, -key, keyLight.xyz, keyLight.w, true)
                  + evaluateHighlightLobe(surface, key, diffuseLight.xyz, keyLight.w, false)
                  + evaluateHighlightLobe(surface, -key, diffuseLight.xyz, keyLight.w, false));
}

// highlightVibrancy: luminance gain 0.912, chroma gain 1.1765, bias 0.147, limited to white.
vec4 applyHighlightVibrancy(vec4 color, float highlight) {
    vec3 lifted = 1.1765 * color.rgb + (0.912 - 1.1765) * dot(color.rgb, kRec709Luma) + 0.147 * color.a;
    return vec4(mix(color.rgb, clamp(lifted, vec3(0.0), vec3(color.a)), highlight), color.a);
}

// ---- the bevel catchlight: ours, not IPR's ---------------------------------

// How much of a light `at` (points from the center) reaches the outline at q. A straight
// edge lights up before the light only and fades along its length, however long it is.
float pointLight(vec2 q, vec2 normal, vec2 at) {
    vec2 halfSize = shape0.zw / frame.w, away = at - q;
    float beyond = abs(dot(away, normal)), along = dot(away, vec2(-normal.y, normal.x));
    float rise = min(beyond, 120.0) + spot.z;
    float squared = rise * rise / (rise * rise + along * along);
    float dim = 1.0 + pow(max(beyond - spot.w, 0.0) / spot.z, 2.0);
    float side = smoothstep(-0.3, 0.3, dot(at, normal) / dot(halfSize, abs(normal)));
    return squared * squared * side / (dim * dim);
}

// White over the bevel, brighter toward the light than where it leaves the glass. A crisp core
// and a sheen that ends 3.5 px deep, 1.5 px (UiUi's one point) wide at half height.
vec4 applyBevelCatchlight(vec4 color, GlassSurface surface) {
    float depth = -surface.distance * frame.w / catchlight.w;
    if (depth > 16.0 || catchlight.x <= 0.0)
        return color;
    float toward = surface.lit.x, across = surface.lit.y * (1.0 - toward);
    vec3 white = catchlight.xyz;

    float outline = saturate((1.0 - surface.distance * frame.w) / (surface.aaWidth * frame.w) + 0.5) * (1.0 - surface.coverage);
    float lip = outline * (contour.x * toward + contour.y * across);
    float fade = 1.0 - saturate(depth / 16.0); // long and without an end: a narrow one reads as a second border
    float behind = smoothstep(1.2, 3.5, depth) * fade * fade;
    float shade = contour.w * behind * (toward + 0.4 * across);
    float ink = saturate(lip + shade * surface.coverage);
    color = vec4(color.rgb * (1.0 - ink), color.a + (1.0 - color.a) * ink);

    // White on white paper does not show, so there the light splits: blue on one side of the
    // pointer, pink on the other. Only near it, a far one leaves no color.
    if (contour.z > 0.0) {
        vec3 tint = mix(vec3(0.36, 0.70, 1.0), vec3(1.0, 0.50, 0.74), smoothstep(-55.0, 55.0, surface.along));
        float band = smoothstep(0.6, 2.0, depth) * (1.0 - smoothstep(2.0, 8.0, depth));
        float close = 1.0 - smoothstep(10.0, 90.0, spot.w);
        color = mix(color, vec4(tint, 1.0), contour.z * toward * band * close * surface.coverage);
    }

    float core = 1.0 - smoothstep(0.8, 2.1, depth);
    float sheen = 1.0 - smoothstep(0.0, 3.5, depth);
    float gleam = (0.7 * core + 0.3 * sheen) * (white.z + (white.x - white.z) * toward + (white.y - white.z) * across);
    // The light carries some of the color it leaves the glass with. Gray stays white.
    vec3 hue = (color.rgb + 0.1) / (max(color.r, max(color.g, color.b)) + 0.1);
    return mix(color, vec4(mix(vec3(1.0), hue, 0.4), 1.0), gleam * surface.coverage);
}

void main() {
    vec2 p = gl_FragCoord.xy - frame.xy;
    vec2 v = p - shape0.xy;
    Field field = element(v);
    // fwidth() of the distance, exact at the seams between two damage rectangles too.
    float fw = (abs(field.gradient.x) + abs(field.gradient.y)) / frame.w;
    GlassSurface surface;
    surface.sourceUV = (sourceMap.xy + p * sourceMap.zw) / vec2(textureSize(halfLevel, 0));
    surface.distance = field.distance;
    surface.aaWidth = fw;
    surface.normal = field.normal;
    surface.coverage = saturate(-field.distance / fw + 0.5);
    surface.uvAxis = projectNormalToUV(field.normal);
    surface.ringField = rimStyle.z > 0.0 ? element(v + ringGeometry.xy * frame.w).distance : 0.0;

    vec2 q = v / frame.w;
    // Light that crosses the glass leaves straight across, so it moves along with the
    // pointer, and every 90 points of glass halve it: a bar shows it, a sheet does not.
    float thickness = 2.0 * dot(shape0.zw / frame.w, abs(field.gradient));
    surface.lit = vec2(pointLight(q, field.gradient, spot.xy),
                       pointLight(q, field.gradient, reflect(spot.xy, field.gradient)) * exp2(-thickness / 90.0));
    surface.along = dot(q - spot.xy, vec2(-field.gradient.y, field.gradient.x));
    surface.lit *= 1.0 - 0.5 * smoothstep(20.0, 120.0, spot.w); // half is left for a far pointer

    float highlight = evaluateRimHighlight(surface);
    float ring = evaluateRingShadow(surface);
    vec4 color = vec4(0.0);
    if (surface.coverage > 0.0 || highlight >= kEps || ring >= kEps) {
        color = vec4(evaluateFaceLayer(surface), 1.0) * surface.coverage;
        color = color * (1.0 - ring) + vec4(0.0, 0.0, 0.0, ring);
        if (highlight > kEps)
            color = applyRimLighting(color, highlight, surface);
        color = applyHighlightVibrancy(color, evaluateKeyFillHighlight(surface));
    }
    color = applyBevelCatchlight(color, surface);
    fragColor = shape1.z * clamp(color, 0.0, 1.0);
    mirrorColor = fragColor;
}
)";

} // namespace lumen::glass::shaders
