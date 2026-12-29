#version 450
#extension GL_GOOGLE_include_directive : require

// r_surfaceBufferDebug (REN-23).
#define SURFACE_AO_MODE SURFACE_AO_DEBUG
#include "surface_ao_pass.glsl"
