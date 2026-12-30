#version 450

// Internal backdrop refraction. compile.sh also builds lumen_refract_achromatic from
// this file with -DLG_CHROMA=0, for color-critical controls and dense text.
#define LG_PASS 1
#include "lumen_glass.glsl"
