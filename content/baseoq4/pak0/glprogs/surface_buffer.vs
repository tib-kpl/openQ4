#version 130

// The surface buffer's geometry (REN-23), over the depth the prepass wrote.
// ftransform() keeps the position identical to the fixed-function fill.

uniform vec4 bumpMatrixS, bumpMatrixT;
uniform vec4 blendBumpMatrixS, blendBumpMatrixT;
uniform vec4 specularMatrixS, specularMatrixT;
uniform vec4 alphaMatrixS, alphaMatrixT;

in vec3 attr_Tangent;
in vec3 attr_Bitangent;
in vec3 attr_Normal;

out vec3 vViewPosition;
out vec3 vViewNormal;
out vec3 vViewTangent;
out vec3 vViewBitangent;
out vec2 vBumpTexCoord;
out vec2 vBlendBumpTexCoord;
out vec2 vSpecularTexCoord;
out vec2 vAlphaTexCoord;
out vec4 vVertexColor;

void main() {
	vec4 st = vec4( gl_MultiTexCoord0.xy, 0.0, 1.0 );
	vBumpTexCoord = vec2( dot( st, bumpMatrixS ), dot( st, bumpMatrixT ) );
	vBlendBumpTexCoord = vec2( dot( st, blendBumpMatrixS ), dot( st, blendBumpMatrixT ) );
	vSpecularTexCoord = vec2( dot( st, specularMatrixS ), dot( st, specularMatrixT ) );
	vAlphaTexCoord = vec2( dot( st, alphaMatrixS ), dot( st, alphaMatrixT ) );
	vViewPosition = ( gl_ModelViewMatrix * gl_Vertex ).xyz;
	vViewNormal = mat3( gl_ModelViewMatrix ) * attr_Normal;
	vViewTangent = mat3( gl_ModelViewMatrix ) * attr_Tangent;
	vViewBitangent = mat3( gl_ModelViewMatrix ) * attr_Bitangent;
	vVertexColor = gl_Color;
	gl_Position = ftransform();
}
