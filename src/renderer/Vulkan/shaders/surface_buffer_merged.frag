#version 450
#extension GL_GOOGLE_include_directive : require

// The surface buffer written by the depth prepass (REN-23).
#define SURFACE_BUFFER_MERGED
#include "surface_buffer_pass.glsl"
