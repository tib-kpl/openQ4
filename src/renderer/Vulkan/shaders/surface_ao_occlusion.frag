#version 450
#extension GL_GOOGLE_include_directive : require

// GTAO and its bent normal over the surface buffer (REN-23).
#define SURFACE_AO_MODE SURFACE_AO_OCCLUSION
#include "surface_ao_pass.glsl"
