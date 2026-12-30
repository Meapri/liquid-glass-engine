// Verbatim functions of hyprglass v1.3.0, src/Shaders.hpp (BSD-3-Clause, Copyright (c) 2025 Jeremy
// Trufier, see ../../docs/LICENSE.hyprglass), for gl_test.cpp to compare the port with. Only the
// uniform block and main() are ours. The body of main() is the original's LENS EDGE and RIM REFLECTION.
precision highp float;
uniform vec2 fullSize, glassBoxOffsetPx, glassBoxSizePx, invFullSize;
uniform vec4 radii;
uniform float roundingPower, invRoundingPower;
uniform float lensHeightPx, lensReflection, lensReflectionReachPx, refractionStrength, chromaticAberration, bezelWidthPx;
uniform int part;
layout(location = 0) out vec4 fragColor;
const float LENS_IOR = 1.5;
const float LENS_DISPERSION = 0.25;
const float LENS_REFERENCE_STRENGTH = 0.6;

float lpNorm(vec2 v, float p, float invP) {
    // Exact identity: pow(x^2+y^2, 0.5) == length(v) when p == 2.0 (the
    // Hyprland default). Native sqrt is a single correctly-rounded hardware
    // op vs. two pow()s (exp2/log2-based) + a third pow() for the outer root.
    if (p == 2.0) return length(v);
    return pow(pow(abs(v.x), p) + pow(abs(v.y), p), invP);
}

float pickCornerRadius(vec2 p, vec4 cornerRadii) {
    float top    = p.x < 0.0 ? cornerRadii.x : cornerRadii.y;
    float bottom = p.x < 0.0 ? cornerRadii.w : cornerRadii.z;
    return p.y < 0.0 ? top : bottom;
}

float getRoundedBoxSDF(vec2 posPx, vec2 boxSizePx, vec4 cornerRadii) {
    vec2 p = posPx - boxSizePx * 0.5;
    vec2 halfSize = boxSizePx * 0.5;
    float r = pickCornerRadius(p, cornerRadii);
    float clampedR = min(r, min(halfSize.x, halfSize.y));
    vec2 q = abs(p) - halfSize + clampedR;
    return min(max(q.x, q.y), 0.0) + lpNorm(max(q, 0.0), roundingPower, invRoundingPower) - clampedR;
}

float getCornerSDF(vec2 uv) {
    vec2 boxLocalPx = uv * fullSize - glassBoxOffsetPx;
    return getRoundedBoxSDF(boxLocalPx, glassBoxSizePx, radii);
}

float getBevelSDF(vec2 uv) {
    vec2  H = glassBoxSizePx * 0.5;
    float h = min(H.x, H.y);
    vec2  signedP = uv * fullSize - glassBoxOffsetPx - H;
    float r = min(pickCornerRadius(signedP, radii), h);
    vec2  p = abs(signedP);
    vec2  a = p - H + r;
    float d = min(r - a.x, r - a.y);                      // straight-edge depth
    float B = 4.0 * (a.x + a.y) - 2.0 * r;
    float C = dot(a, a) - r * r;
    float disc = B * B - 28.0 * C;
    if (disc >= 0.0) {
        float dc = (-B + sqrt(disc)) / 14.0;
        if (a.x + 2.0 * dc >= 0.0 && a.y + 2.0 * dc >= 0.0)
            d = dc;                                        // in a corner zone: the rounded contour
    }
    vec2 s = p - H + h;
    return -max(d, h - length(max(s, 0.0)) - min(max(s.x, s.y), 0.0));
}

float lensEdgeSDF(vec2 uv) {
    return roundingPower == 2.0 ? getBevelSDF(uv) : getCornerSDF(uv);
}

float lensBendPx(vec2 n, float surfacePx, float ior, float gain, float capPx) {
    vec2 ray = refract(vec2(0.0, -1.0), n, 1.0 / ior);
    float runPx = surfacePx * ray.x / max(-ray.y, 1e-3);
    return capPx * tanh(clamp(gain * runPx / capPx, -8.0, 8.0));
}

float lensCornerFade(vec2 uv, float rimPx) {
    vec2  halfBox    = glassBoxSizePx * 0.5;
    vec2  fromCenter = uv * fullSize - glassBoxOffsetPx - halfBox;
    float radius     = min(pickCornerRadius(fromCenter, radii), min(halfBox.x, halfBox.y));
    float toCorner   = length(max(halfBox - abs(fromCenter), 0.0));
    return mix(smoothstep(0.0, rimPx, toCorner), 1.0, clamp(radius / rimPx, 0.0, 1.0));
}

void main() {
    vec2 uv = gl_FragCoord.xy / fullSize;
    float cornerSdf = getCornerSDF(uv), bevelSdf = lensEdgeSDF(uv);
    float rimDepthPx = max(-bevelSdf, 0.0);
    vec4 a = vec4(bevelSdf, cornerSdf, 0.0, 0.0), b = vec4(0.0), c = vec4(0.0);
    if (rimDepthPx < bezelWidthPx) {
        vec2 lensInward = vec2(0.0), lensNormal;
        float lensSurfacePx, lensCornerWeight;
        float u    = 1.0 - rimDepthPx / bezelWidthPx; // 1 at the edge, 0 at the rim's inner side
        float rise = sqrt(max(1.0 - u * u, 0.0));
        lensSurfacePx = lensHeightPx * rise;
        lensNormal    = normalize(vec2(-u / bezelWidthPx, rise / max(lensHeightPx, 1e-3)));

        vec2 grad = vec2(lensEdgeSDF(uv + vec2(invFullSize.x, 0.0)) - bevelSdf,
                         lensEdgeSDF(uv + vec2(0.0, invFullSize.y)) - bevelSdf);
        float gradLen = length(grad);
        if (gradLen > 1e-4) lensInward = -grad / gradLen;

        lensCornerWeight = lensCornerFade(uv, bezelWidthPx);
        float gain   = refractionStrength / LENS_REFERENCE_STRENGTH * lensCornerWeight;
        float spread = chromaticAberration * LENS_DISPERSION;
        b.x = lensBendPx(lensNormal, lensSurfacePx, max(LENS_IOR - spread, 1.0), gain, bezelWidthPx);
        b.y = lensBendPx(lensNormal, lensSurfacePx, LENS_IOR, gain, bezelWidthPx);
        b.z = lensBendPx(lensNormal, lensSurfacePx, LENS_IOR + spread, gain, bezelWidthPx);
        vec2 mirrored = reflect(vec2(0.0, -1.0), lensNormal); // (inward, up)
        // mirrored downward it lands on the backdrop just outside the edge; mirrored
        // upward it sees the surroundings, read as far out as the sample reaches
        // (one formula for both, so the reach has no seam where the slope crosses 45 degrees)
        float runPx   = lensSurfacePx * -mirrored.x / max(-mirrored.y, 1e-3);
        float reachPx = lensReflectionReachPx * tanh(min((rimDepthPx + runPx) / lensReflectionReachPx, 8.0));
        float straight = lensReflection * u;
        float fresnel  = straight + (1.0 - straight) * pow(1.0 - clamp(lensNormal.y, 0.0, 1.0), 5.0);
        a.zw = lensInward;
        c = vec4(reachPx, clamp(lensReflection * fresnel * lensCornerWeight, 0.0, 1.0), lensCornerWeight, 1.0);
    }
    fragColor = part == 0 ? a : part == 1 ? b : c;
}
