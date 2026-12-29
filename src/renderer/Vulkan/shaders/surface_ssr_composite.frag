#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_terminate_invocation : require

// The reflections over the lit scene (REN-23).
#define SURFACE_SSR_MODE SURFACE_SSR_COMPOSITE
#include "surface_ssr_pass.glsl"
