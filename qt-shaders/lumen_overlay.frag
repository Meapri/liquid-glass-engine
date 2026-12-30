#version 450

// Procedural fallback over a backdrop this process cannot sample. It cannot guard ink by
// itself: set legibility.w or draw an opaque plate under text.
#define LG_PASS 2
#include "lumen_glass.glsl"
