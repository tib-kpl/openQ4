#version 450
#extension GL_GOOGLE_include_directive : require

// One axis of the GTAO tent filter (REN-23).
#define SURFACE_AO_MODE SURFACE_AO_FILTER
#include "surface_ao_pass.glsl"
