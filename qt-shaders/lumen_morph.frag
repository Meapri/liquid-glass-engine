#version 450

// Two capsules merging like droplets: shape0 and shape1, mergePx is the smooth-min support.
// A gap closes at mergePx / 3. No conditional branch, one achromatic tap.
#define LG_PASS 3
#define LG_COUNT 2
#include "lumen_glass.glsl"
