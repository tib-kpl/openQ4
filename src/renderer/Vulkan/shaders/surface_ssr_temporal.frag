#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_terminate_invocation : require

// Reflections joined with the last frames (REN-23).
#define SURFACE_SSR_MODE SURFACE_SSR_TEMPORAL
#include "surface_ssr_pass.glsl"
