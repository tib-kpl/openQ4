// Inputs and outputs of the surface buffer's occlusion passes (REN-23). Each
// surface_ao_*.frag defines the one pass it is (SURFACE_AO_MODE), a fullscreen
// triangle over a lower-origin target.

#define SURFACE_AO_LINEAR 0
#define SURFACE_AO_MIP 1
#define SURFACE_AO_OCCLUSION 2
#define SURFACE_AO_TEMPORAL 3
#define SURFACE_AO_FILTER 4
#define SURFACE_AO_FIELD 5
#define SURFACE_AO_DEBUG 6

layout(set = 0, binding = 0) uniform sampler2D LinearDepth;
layout(set = 1, binding = 0) uniform sampler2D SurfaceMap;
layout(set = 2, binding = 0) uniform sampler2D FinalDepth;
layout(set = 3, binding = 0) uniform sampler2D Occlusion;
#if SURFACE_AO_MODE == SURFACE_AO_TEMPORAL
layout(set = 4, binding = 0) uniform sampler2D History;
layout(set = 5, binding = 0) uniform sampler2D HistoryInfo;
#else
layout(set = 4, binding = 0) uniform sampler2D ClassicDepth;
#endif

layout(std140, set = 6, binding = 0) uniform OcclusionBlock {
	vec4 projection;
	vec4 depthInfo;
	vec4 params;
	vec4 viewInfo;
	vec4 sourceInfo;
	vec4 bentInfo;
	vec4 frameInfo;
	vec4 filterInfo;
	vec4 viewToWorld0, viewToWorld1, viewToWorld2;
	vec4 reproject0, reproject1, reproject2;
	vec4 previousProjection;
};

layout(location = 0) out vec4 outValue;
#define SURFACE_AO_OUT outValue
#if SURFACE_AO_MODE == SURFACE_AO_TEMPORAL
layout(location = 1) out vec4 outInfo;
#define SURFACE_AO_OUT_INFO outInfo
#endif

#include "surface_ao.glsl"
