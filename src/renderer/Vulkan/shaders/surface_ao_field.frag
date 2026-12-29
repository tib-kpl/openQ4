#version 450
#extension GL_GOOGLE_include_directive : require

// The occlusion field the lit passes read (REN-23).
#define SURFACE_AO_MODE SURFACE_AO_FIELD
#include "surface_ao_pass.glsl"
