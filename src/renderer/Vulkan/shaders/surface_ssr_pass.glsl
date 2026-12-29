// Inputs and outputs of the surface buffer's reflection passes (REN-23). Each
// surface_ssr_*.frag defines the one pass it is (SURFACE_SSR_MODE), a
// fullscreen triangle. Pixels that reflect nothing end at once: their target is
// cleared, or keeps the scene.

#define SURFACE_SSR_TRACE 0
#define SURFACE_SSR_TEMPORAL 1
#define SURFACE_SSR_FILTER 2
#define SURFACE_SSR_COMPOSITE 3

layout(set = 0, binding = 0) uniform sampler2D LinearDepth;
layout(set = 1, binding = 0) uniform sampler2D SurfaceMap;
#if SURFACE_SSR_MODE == SURFACE_SSR_TEMPORAL
layout(set = 2, binding = 0) uniform sampler2D History;
#else
layout(set = 2, binding = 0) uniform sampler2D SceneColor;
#endif
#if SURFACE_SSR_MODE == SURFACE_SSR_TRACE
layout(set = 3, binding = 0) uniform samplerCube RoomCube;
#else
layout(set = 3, binding = 0) uniform sampler2D Reflection;
#endif
layout(set = 4, binding = 0) uniform sampler2D ReflectionInfo;
#if SURFACE_SSR_MODE == SURFACE_SSR_TEMPORAL
layout(set = 5, binding = 0) uniform sampler2D HistoryInfo;
#else
layout(set = 5, binding = 0) uniform sampler2D DecalMask;
#endif

layout(std140, set = 6, binding = 0) uniform ReflectionBlock {
	vec4 projection;
	vec4 viewInfo;
	vec4 sourceInfo;
	vec4 sceneInfo;
	vec4 march;
	vec4 material;
	vec4 frameInfo;
	vec4 passInfo;
	vec4 viewToWorld0, viewToWorld1, viewToWorld2;
	vec4 reproject0, reproject1, reproject2;
	vec4 previousProjection;
};

layout(location = 0) out vec4 outValue;
#define SURFACE_SSR_OUT outValue
#if SURFACE_SSR_MODE == SURFACE_SSR_TRACE || SURFACE_SSR_MODE == SURFACE_SSR_TEMPORAL
layout(location = 1) out vec4 outInfo;
#define SURFACE_SSR_OUT_INFO outInfo
#endif
#define SURFACE_SSR_SKIP terminateInvocation

#include "surface_ssr.glsl"
