#version 450

// Liquid Glass Engine | fragment reference. See docs/01-optical-math.md.
// glslangValidator -V -S frag -DLG_PASS=1 ... optics_reference.glsl
// For qsb give this file a .frag name (a temporary symlink is fine).
//
//   LG_PASS=0  compositor, opaque linear backdrop -> premultiplied layer
//           1  Qt Quick internal backdrop (default, encoded SDR by default)
//           2  Qt Quick procedural overlay, no sampler
//           3  branchless capsule union, LG_COUNT=2/3/4, one achromatic tap
//              or zero with LG_MORPH_OVERLAY=1
// LG_LINEAR=1 means linear RGB on BOTH sides of this shader. Hardware sRGB
// texture decode + framebuffer encode also qualify. See the Qt caveats.
// LG_CHROMA=0 removes dispersion from passes 0 and 1 at compile time.
// LG_GRAD=1 uses textureGrad for hosts providing an anisotropic sampler.
// Set the last mip on the sampler/texture in that mode. Default: explicit LOD.
// LG_FINE=1 requests per-row/column gradients on desktop GL or Vulkan.
// Leave at 0 for a qsb pack that also targets OpenGL ES.
// LG_PYRAMID=1 on pass 0 binds separate half/quarter linear textures at 1,2.
// The clear center still reads just the half level. Set frame.z=1.
// LG_POWER=4 (default) or 2 (circular corners, C1 joins).
// LG_CONTOUR=0 handles every radius. Specialize to 1 for ordinary panels
// with r+bevel+2 <= minHalf, 2 for full radius (r=minHalf) only.
// All lengths are physical, axis-aligned output pixels. Origin is top left.
// Source-over onto the original scene with ONE, ONE_MINUS_SRC_ALPHA.
// Capture the backdrop separately. Never sample the current attachment.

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
#define LG_LINEAR (LG_PASS == 0)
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
#ifndef LG_PYRAMID
#define LG_PYRAMID 0
#endif
#ifndef LG_CONTOUR
#define LG_CONTOUR 0
#endif
#if LG_PASS < 0 || LG_PASS > 3 || LG_COUNT < 2 || LG_COUNT > 4
#error Invalid LG_PASS or LG_COUNT
#endif
#if (LG_POWER != 2 && LG_POWER != 4) || LG_CONTOUR < 0 || LG_CONTOUR > 2
#error Invalid LG_POWER or LG_CONTOUR
#endif
#if LG_PYRAMID && (LG_PASS != 0 || LG_GRAD || !LG_LINEAR)
#error Separate levels require pass 0 with explicit LOD and linear RGB
#endif
#define LG_OVERLAY (LG_PASS == 2 || (LG_PASS == 3 && LG_MORPH_OVERLAY))
#define LG_SPLIT (LG_CHROMA && LG_PASS < 2)

layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;

// Keep identical offsets in every variant. Use vector4d for packed QML data,
// never QColor (which would premultiply the parameters). The default Quick
// vertex stage owns the matrix. A compositor may bind the same block.
layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;      //   0
    float qt_Opacity;    //  64   set to 1 for compositor
    float radiusPx;      //  68   quartic corner radius, >= 1
    float bevelPx;       //  72   bevel width, >= 1
    float mergePx;       //  76   positive smin support, pass 3
    vec4 frame;          //  80   padded quad width, height, last mip, hair width
    vec4 shape0;         //  96   center.xy, half extents.zw, relative to quad
    vec4 shape1;         // 112   pass 3 only. Shorter half extent = capsule radius
    vec4 shape2;         // 128
    vec4 shape3;         // 144
    vec4 sourceMap;      // 160   origin in texels, signed texels per output px
    vec4 optical;        // 176   height / width, blue scale excess, saturation, light
    vec4 legibility;     // 192   target gray (0/1), knee, positive span, overlay scrim
    vec4 overlay;        // 208   w = hair alpha. Sampled: xyz = flat optical depths.
                         //       Zero tap: xyz = estimated Y, body alpha, linear gray.
};

#if !LG_OVERLAY
layout(binding = 1) uniform sampler2D backdrop;
#if LG_PYRAMID
layout(binding = 2) uniform sampler2D quarterBackdrop;
#endif
#endif

const vec3 LUMA = vec3(0.2126, 0.7152, 0.0722);
const vec2 KEY = vec2(-0.6, -0.8); // screen y points down
const float EPS = 1e-8;

float sq(float x) { return x * x; }
float fourth(float x) { return sq(sq(x)); }
float sat(float x) { return clamp(x, 0.0, 1.0); }
float heightRatio() { return clamp(optical.x, 0.0, 0.80); }

// Uniform bounds. A bevel wider than a tight corner can fold the ray map.
// For morphs use the smallest active capsule in the whole group.
float bevelWidth() {
    float m = min(shape0.z, shape0.w);
#if LG_PASS == 3
    m = min(m, min(shape1.z, shape1.w));
#if LG_COUNT >= 3
    m = min(m, min(shape2.z, shape2.w));
#endif
#if LG_COUNT >= 4
    m = min(m, min(shape3.z, shape3.w));
#endif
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
// Normalizing it before tracing would create a singularity at a liquid neck.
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

// The polynomial dome h = H*(1-t^4) has finite rim slope. It meets the
// plane with zero slope AND zero curvature. slope = -gradient(h).
struct Surface {
    float t;
    float level;
    vec2 slope;
    float slope2;
};

Surface dome(Field f, float width) {
    float t = sat(1.0 + f.d / width);
    float t3 = t * t * t;
    vec2 slope = (4.0 * heightRatio() * t3) * f.g;
    return Surface(t, 1.0 - t3 * t, slope, dot(slope, slope));
}

#if !LG_OVERLAY
struct Ray {
    vec2 shift;       // subtract this OUTWARD vector from the destination
    float path;       // optical path divided by the flat thickness H
    float rimScale;   // one-sided footprint guard at the outer AA seam
};

Ray traceRay(Surface s, float width) {
#if LG_PASS != 3
    // Reconverge before the texture footprint derivatives in sampleScene.
    if (s.t == 0.0)
        return Ray(vec2(0.0), 1.0, 1.0);
#endif
    // Orthographic air -> n=1.5. tan(theta_i - theta_t) = |slope| * q.
    // Reduce Snell algebraically instead of evaluating angles or refract()
    // three times. The refracted ray lands on the flat back face.
    float q = 1.25 / (2.25 + sqrt(2.25 + 1.25 * s.slope2));
    float h = (heightRatio() * width) * s.level;
    float t4 = 1.0 - s.level;
    return Ray((h * q) * s.slope, s.level * sqrt(1.0 + q * q * s.slope2),
               1.0 + q * s.slope2 * t4 * t4);
}

#if LG_PYRAMID
// D1 is exactly twice the size of D2 on each axis. One D1 texel is
// half a D2 texel. Both textures use linear filtering on their level 0.
vec3 readLevels(vec2 coord, vec2 size, vec2 invSize, float lod) {
    vec3 fine = textureLod(backdrop, coord * invSize, 0.0).rgb;
    if (lod > 0.0) {
        vec2 coarseUV = clamp(coord, vec2(1.0), size - 1.0) * invSize;
        vec3 coarse = textureLod(quarterBackdrop, coarseUV, 0.0).rgb;
        fine = mix(fine, coarse, min(lod, 1.0));
    }
    return fine;
}
#endif

vec3 sampleScene(vec2 p, Ray ray) {
    vec2 size = vec2(textureSize(backdrop, 0));
    vec2 invSize = 1.0 / size;
    vec2 scale = sourceMap.zw;
    vec2 mapped = (p - ray.shift) * scale;
    vec2 center = sourceMap.xy + mapped;

    // Differentiate the UNCLAMPED, WARPED map in source texels. This must
    // run for the entire quad before any per-pixel exit or sampling branch.
    // Largest row sum of J^T J bounds sigma_max^2, including shear. A
    // one-sided guard covers quads whose other lane is outside the dome.
#if LG_FINE
    // Coarse derivatives can select different rows on y-flipped targets.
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
    rho2 = max(rho2, sq(density * ray.rimScale));
    float lod = min(frame.z, 0.5 * log2(max(1.0, rho2)));
#endif

    // Dedicated texture, clamp-to-edge at every mip. Never sample a packed
    // atlas through a partial clamp. The host must isolate the capture.
    vec2 lo = vec2(0.5);
    vec2 hi = size - lo;
    vec2 green = clamp(center, lo, hi);
#if LG_PYRAMID
    vec3 c = readLevels(green, size, invSize, lod);
#elif LG_GRAD
    vec3 c = decodeInput(textureGrad(backdrop, green * invSize, gx, gy).rgb);
#else
    vec3 c = decodeInput(textureLod(backdrop, green * invSize, lod).rgb);
#endif

#if LG_SPLIT
    // First-order Cauchy dispersion around the d line. The blue displacement
    // is larger. Keep even the red ray strictly inward in the open bevel.
    // A zero-height rim, flat core or zero dispersion can issue only one tap.
    float shift2 = dot(ray.shift, ray.shift);
    float blue = clamp(optical.y, 0.0, 0.30);
    if (shift2 * blue * blue > 0.25) {
        float excess = min(blue, 0.85 * inversesqrt(shift2));
        vec2 delta = ray.shift * excess * scale;
        vec2 r = clamp(center + 0.43076036 * delta, lo, hi);
        vec2 b = clamp(center - delta, lo, hi);
        vec2 dr = (r - green) / scale;
        vec2 db = (b - green) / scale;
        float sep2 = max(dot(dr, dr), dot(db, db));
        // Actual clamped separation in device pixels, not the main bend.
        // Blend the added channels from zero at the execution threshold.
        if (sep2 > 0.25) {
            float fade = smoothstep(0.25, 0.64, sep2);
#if LG_GRAD
            // Share green's footprint for subpixel side rays. All derivative
            // operations ran above, even for pixels that skip these taps.
            vec3 side = vec3(textureGrad(backdrop, r * invSize, gx, gy).r,
                             0.0,
                             textureGrad(backdrop, b * invSize, gx, gy).b);
#else
            float sideLod = min(frame.z, lod + log2(1.0 + 2.0 * excess));
#if LG_PYRAMID
            vec3 side = vec3(readLevels(r, size, invSize, sideLod).r, 0.0,
                             readLevels(b, size, invSize, sideLod).b);
#else
            vec3 side = vec3(textureLod(backdrop, r * invSize, sideLod).r,
                             0.0,
                             textureLod(backdrop, b * invSize, sideLod).b);
#endif
#endif
            c.rb = mix(c.rb, decodeInput(side).rb, fade);
        }
    }
#endif
    return c;
}

vec3 transmit(vec3 c, float path) {
    // Natural optical depths at the center. The second-order exponential is for
    // THIN glass only. At max(tau) <= 0.06 the error is below 3.6e-5.
    vec3 tau = min(vec3(0.06), overlay.xyz * path);
    vec3 transmitted = c * (1.0 - tau * (1.0 - 0.5 * tau));
    float y = dot(transmitted, LUMA);
    float gain = 1.0 - 0.08 * y;
    vec3 saturated = mix(vec3(y), transmitted, optical.z);
    return clamp(gain * saturated, 0.0, 1.0);
}

// Guard the final *linear* luminance, after all highlights and clipping.
// Select one ink polarity for the whole label. The shoulder is C1 at knee
// and tends to knee+span. A knee of 1 disables it on decorative surfaces.
vec3 protectInk(vec3 c) {
    float y = dot(c, LUMA);
    float target = legibility.x;
    float risk = mix(y, 1.0 - y, target);
    float above = max(risk - legibility.y, 0.0);
    float alpha = sq(above) / max(EPS, risk * (above + legibility.z));
    return mix(c, vec3(target), alpha);
}
#endif

// Return white reflection and dark attenuation as separate coverages.
// The second lobe is a restrained artistic proxy for an internal caustic.
vec2 lighting(Surface s, float y) {
#if LG_PASS != 3
    if (s.t == 0.0)
        return vec2(0.0);
#endif
    float nz = inversesqrt(1.0 + s.slope2);
    float along = dot(s.slope, KEY) * nz;
    float grazing = 1.0 - nz;
    float fresnel = 0.04 + 0.96 * fourth(grazing) * grazing;
    float halfDot = max(0.0, 0.68 * along + 0.73321211 * nz);
    float key = fourth(fourth(halfDot));
    float back = max(-along, 0.0);
    float band = 4.0 * s.t * (1.0 - s.t);
    float shine = 0.62 * (fresnel - 0.04)
                + 0.46 * (1.0 - nz * nz) * key + 0.16 * back * back * band;
    float shade = (0.055 + 0.095 * y) * back * s.t;
    return clamp(vec2(shine * (1.0 - 0.55 * y), shade) * optical.w, 0.0, 1.0);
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
    vec2 light = lighting(s, y);
    float a = overlay.y;
    float gray = overlay.z * a;
    gray *= 1.0 - light.y;
    a += (1.0 - a) * light.y;
    gray = mix(gray, 1.0, light.x);
    a = mix(a, 1.0, light.x);
    // Encode straight RGB before premultiplication. Apply the safety scrim
    // in the ACTUAL destination blend space, last of all face operations.
    vec3 premul = encodeOutput(vec3(gray / max(a, EPS))) * a;
    premul = mix(premul, vec3(legibility.x), legibility.w);
    a = mix(a, 1.0, legibility.w);
    vec4 face = vec4(premul, a);
#else
    Ray ray = traceRay(s, width);
    vec3 raw = sampleScene(p, ray);
    float y = dot(raw, LUMA);
    vec3 body = transmit(raw, ray.path);
    vec2 light = lighting(s, y);
    body = mix(body * (1.0 - light.y), vec3(1.0), light.x);
    vec4 face = vec4(encodeOutput(protectInk(body)), 1.0);
#endif

    float hairGray = 1.0 - smoothstep(0.08, 0.65, y);
    // This decorative gray is specified directly in destination space.
    vec4 hair = vec4(vec3(hairGray), 1.0);
    fragColor = qt_Opacity * (cover * face + ring * hair);
}
