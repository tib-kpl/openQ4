// Inputs and outputs of the surface buffer (REN-23): normal, roughness and
// metalness of the nearest opaque surface. With SURFACE_BUFFER_MERGED the
// depth prepass itself writes it, beside the scene.

layout(set = 0, binding = 0) uniform sampler2D BumpMap;
layout(set = 1, binding = 0) uniform sampler2D SpecularMap;
layout(set = 2, binding = 0) uniform sampler2D AlphaMap;
layout(set = 3, binding = 0) uniform sampler2D BlendBumpMap;
layout(set = 4, binding = 0) uniform sampler2D BlendSpecularMap;
layout(set = 5, binding = 0) uniform sampler2D MetallicMap;

layout(std140, set = 6, binding = 0) uniform SurfaceBlock {
	vec4 bumpMatrixS, bumpMatrixT;
	vec4 blendBumpMatrixS, blendBumpMatrixT;
	vec4 specularMatrixS, specularMatrixT;
	vec4 alphaMatrixS, alphaMatrixT;
	vec4 normalInfo;
	vec4 response;
	vec4 specularColor;
	vec4 layerInfo;
	vec4 alphaInfo;
};

layout(location = 0) in vec3 vViewPosition;
layout(location = 1) in vec3 vViewNormal;
layout(location = 2) in vec3 vViewTangent;
layout(location = 3) in vec3 vViewBitangent;
layout(location = 4) in vec2 vBumpTexCoord;
layout(location = 5) in vec2 vBlendBumpTexCoord;
layout(location = 6) in vec2 vSpecularTexCoord;
layout(location = 7) in vec2 vAlphaTexCoord;
layout(location = 8) in vec4 vVertexColor;

#ifdef SURFACE_BUFFER_MERGED
layout(location = 0) out vec4 outColor;
layout(location = 1) out vec4 outSurface;
#else
layout(location = 0) out vec4 outSurface;
#endif

#include "surface_buffer.glsl"

void main() {
	// Every fetch comes before the discard: its derivatives need the whole quad.
	float alpha = CoverageAlpha();
	outSurface = SurfaceTexel();
#ifdef SURFACE_BUFFER_MERGED
	// The scene takes the black and the alpha of a depth-fill draw.
	outColor = vec4( 0.0, 0.0, 0.0, alphaInfo.x > 2.5 ? 1.0 : alpha );
#endif
	if ( !Covered( alpha ) ) {
		discard;
	}
}
