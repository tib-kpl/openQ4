#version 450
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_terminate_invocation : require

// One axis of the blur a rough surface gives its reflection (REN-23).
#define SURFACE_SSR_MODE SURFACE_SSR_FILTER
#include "surface_ssr_pass.glsl"
