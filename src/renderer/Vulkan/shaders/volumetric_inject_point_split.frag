#version 450

// REN-09 volumetric march through a point light's static and movers shadow
// cubes; see volumetric_inject.glsl.

#extension GL_GOOGLE_include_directive : require
#define VOL_SHADOW_POINT 1
#define VOL_SHADOW_POINT_SPLIT 1
#include "volumetric_inject.glsl"
