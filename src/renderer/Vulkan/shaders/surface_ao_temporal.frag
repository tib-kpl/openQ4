#version 450
#extension GL_GOOGLE_include_directive : require

// GTAO joined with its last frames (REN-23).
#define SURFACE_AO_MODE SURFACE_AO_TEMPORAL
#include "surface_ao_pass.glsl"
