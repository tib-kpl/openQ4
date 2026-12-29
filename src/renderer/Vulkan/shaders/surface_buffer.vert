#version 450

// The surface buffer's geometry (REN-23), over the depth the prepass wrote:
// the position is built as that pass and every later EQUAL pass build it.

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec4 inColor;
layout(location = 2) in vec3 inNormal;
layout(location = 3) in vec3 inTangent0;
layout(location = 4) in vec3 inTangent1;
layout(location = 5) in vec2 inTexCoord;

layout(push_constant) uniform SurfacePush {
	mat4 mvp;
	vec4 modelViewRow0;
	vec4 modelViewRow1;
	vec4 modelViewRow2;
} pc;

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

layout(location = 0) out vec3 vViewPosition;
layout(location = 1) out vec3 vViewNormal;
layout(location = 2) out vec3 vViewTangent;
layout(location = 3) out vec3 vViewBitangent;
layout(location = 4) out vec2 vBumpTexCoord;
layout(location = 5) out vec2 vBlendBumpTexCoord;
layout(location = 6) out vec2 vSpecularTexCoord;
layout(location = 7) out vec2 vAlphaTexCoord;
layout(location = 8) out vec4 vVertexColor;

vec3 ToView( vec4 v ) {
	return vec3( dot( pc.modelViewRow0, v ), dot( pc.modelViewRow1, v ), dot( pc.modelViewRow2, v ) );
}

void main() {
	vec4 st = vec4( inTexCoord, 0.0, 1.0 );
	vBumpTexCoord = vec2( dot( st, bumpMatrixS ), dot( st, bumpMatrixT ) );
	vBlendBumpTexCoord = vec2( dot( st, blendBumpMatrixS ), dot( st, blendBumpMatrixT ) );
	vSpecularTexCoord = vec2( dot( st, specularMatrixS ), dot( st, specularMatrixT ) );
	vAlphaTexCoord = vec2( dot( st, alphaMatrixS ), dot( st, alphaMatrixT ) );
	vViewPosition = ToView( vec4( inPosition, 1.0 ) );
	vViewNormal = ToView( vec4( inNormal, 0.0 ) );
	vViewTangent = ToView( vec4( inTangent0, 0.0 ) );
	vViewBitangent = ToView( vec4( inTangent1, 0.0 ) );
	vVertexColor = inColor;
	gl_Position = pc.mvp * vec4( inPosition, 1.0 );
}
