// Copyright (C) 2026 DarkMatter Productions
#ifndef OPENQ4_SURFACE_BUFFER_CORE_H
#define OPENQ4_SURFACE_BUFFER_CORE_H

#include <cmath>
#include <cstddef>

// The surface buffer (REN-23): one RGBA16F texel per scene pixel, drawn over
// the finished depth prepass of a main view.
//
//   x, y  octahedral bump normal in OpenGL eye space (+X right, +Y up, the
//         viewer on +Z)
//   z     perceptual roughness, 0..1
//   w     surface kind + 0.5 * metalness; 0 where no surface was drawn
//
// Its rows run like the scene target's: bottom to top in OpenGL, and on Vulkan
// too wherever surfaceBufferView_t::topDown is false. The normal's axes never
// change with them. This header holds what the OpenGL and Vulkan owners and their
// shaders share: the encoding, the depth pyramid, the bent-normal integral,
// the history test, how strongly a surface reflects and the uniform blocks. The
// GLSL in glprogs/surface_ao.fs and surface_ssr.fs, and in Vulkan/shaders
// surface_ao.glsl and surface_ssr.glsl, mirrors the functions here.
namespace openq4 {
namespace surface_buffer {

enum surfaceKind_t {
	SURFACE_KIND_NONE = 0,
	SURFACE_KIND_STATIC = 1,	// world geometry and models that stand still: usable with camera reprojection
	SURFACE_KIND_MOVING = 2,	// moved, skinned or deformed since the last frame
	SURFACE_KIND_WEAPON = 3		// drawn in the view weapon's depth range; its depth is not a scene depth
};

// Who asked for the buffer this frame. The buffer exists only while one of
// them does.
enum surfaceConsumer_t {
	SURFACE_CONSUMER_OCCLUSION = 1,		// GTAO and its reference
	SURFACE_CONSUMER_REFLECTION = 2,	// screen-space reflections
	SURFACE_CONSUMER_DEBUG = 4
};

// The r_surfaceBufferDebug value the reflection pass answers itself.
static const int SURFACE_DEBUG_REFLECTION = 12;

// Why a view draws without the buffer. SURFACE_DECLINE_NONE means it has one.
enum surfaceDecline_t {
	SURFACE_DECLINE_NONE = 0,
	SURFACE_DECLINE_OFF,
	SURFACE_DECLINE_NO_CONSUMER,
	SURFACE_DECLINE_METHOD,
	SURFACE_DECLINE_NO_VIEW,
	SURFACE_DECLINE_SUBVIEW,
	SURFACE_DECLINE_PORTAL_SKY,
	SURFACE_DECLINE_XRAY,
	SURFACE_DECLINE_OBLIQUE_PLANE,
	SURFACE_DECLINE_PROJECTION,
	SURFACE_DECLINE_GLSL,
	SURFACE_DECLINE_CONTEXT,
	SURFACE_DECLINE_LEGACY_CORRIDOR,
	SURFACE_DECLINE_MODERN_OWNER,
	SURFACE_DECLINE_RAY_TRACED,
	SURFACE_DECLINE_TARGET_FORMAT,
	SURFACE_DECLINE_ALLOCATION,
	SURFACE_DECLINE_PROGRAM,
	SURFACE_DECLINE_COUNT
};

inline const char *DeclineName( int reason ) {
	static const char *const names[SURFACE_DECLINE_COUNT] = {
		"none", "off", "no-consumer", "ssao-method", "no-world-view", "subview", "portal-sky", "xray",
		"oblique-near-plane", "projection", "glsl130-unavailable", "core-profile-unsupported",
		"apple-gl21-corridor", "modern-visible-path", "ray-traced-ao", "target-format", "allocation", "program"
	};
	return reason >= 0 && reason < SURFACE_DECLINE_COUNT ? names[reason] : "unknown";
}

static const int	SURFACE_DEPTH_MIPS = 4;			// prefiltered depth levels above the full-size one
static const float	SURFACE_MAX_DEPTH = 60000.0f;	// largest stored view depth
static const float	SURFACE_MIN_ROUGHNESS = 0.045f;
static const float	SURFACE_PI = 3.14159265358979f;

inline float Clamp( float value, float low, float high ) {
	return value < low ? low : ( value > high ? high : value );
}

inline float Dot( const float a[3], const float b[3] ) {
	return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

inline void Normalize( float v[3] ) {
	const float lengthSq = Dot( v, v );
	if ( lengthSq > 1.0e-20f ) {
		const float inverse = 1.0f / std::sqrt( lengthSq );
		v[0] *= inverse;
		v[1] *= inverse;
		v[2] *= inverse;
	} else {
		v[0] = v[1] = 0.0f;
		v[2] = 1.0f;
	}
}

// ---- texel encoding

inline void EncodeOctahedral( const float normal[3], float out[2] ) {
	const float sum = std::fabs( normal[0] ) + std::fabs( normal[1] ) + std::fabs( normal[2] );
	const float scale = sum > 1.0e-12f ? 1.0f / sum : 0.0f;
	float x = normal[0] * scale;
	float y = normal[1] * scale;
	if ( normal[2] < 0.0f ) {
		const float foldedX = ( 1.0f - std::fabs( y ) ) * ( x >= 0.0f ? 1.0f : -1.0f );
		const float foldedY = ( 1.0f - std::fabs( x ) ) * ( y >= 0.0f ? 1.0f : -1.0f );
		x = foldedX;
		y = foldedY;
	}
	out[0] = x;
	out[1] = y;
}

inline void DecodeOctahedral( const float encoded[2], float out[3] ) {
	out[0] = encoded[0];
	out[1] = encoded[1];
	out[2] = 1.0f - std::fabs( encoded[0] ) - std::fabs( encoded[1] );
	const float fold = out[2] < 0.0f ? -out[2] : 0.0f;
	out[0] += out[0] >= 0.0f ? -fold : fold;
	out[1] += out[1] >= 0.0f ? -fold : fold;
	Normalize( out );
}

inline float EncodeKind( int kind, float metalness ) {
	return kind == SURFACE_KIND_NONE ? 0.0f : (float)kind + 0.5f * Clamp( metalness, 0.0f, 1.0f );
}

inline void DecodeKind( float packed, int &kind, float &metalness ) {
	kind = (int)std::floor( packed + 0.125f );
	metalness = kind > 0 ? Clamp( ( packed - (float)kind ) * 2.0f, 0.0f, 1.0f ) : 0.0f;
}

// ---- material response of a classic (diffuse / bump / specular) material

struct classicMaterial_t {
	bool	mirror;
	bool	metal;				// the material's surface type or name says metal
	bool	specularStage;
	float	specularLuminance;	// of the specular stage's color
};

// Roughness and metalness before the specular map; the shader then lowers the
// roughness by a quarter of the lit specular texel's luminance
// (ClassicRoughness). The ray-traced G-buffer uses the same numbers, so a
// surface reflects alike in both.
inline void ClassicResponse( const classicMaterial_t &material, float &roughness, float &metalness ) {
	if ( material.mirror ) {
		roughness = SURFACE_MIN_ROUGHNESS;
		metalness = 1.0f;
		return;
	}
	const float luminance = material.specularLuminance;
	if ( material.metal ) {
		roughness = material.specularStage ? Clamp( 0.58f - luminance * 0.35f, 0.16f, 0.65f ) : 0.34f;
		metalness = material.specularStage ? Clamp( 0.08f + luminance * 0.08f, 0.08f, 0.16f ) : 0.12f;
		return;
	}
	roughness = material.specularStage ? Clamp( 0.82f - luminance * 0.38f, 0.24f, 0.88f ) : 0.72f;
	metalness = 0.0f;
}

inline float ClassicRoughness( float roughness, float texelLuminance ) {
	return Clamp( roughness - texelLuminance * 0.25f, 0.12f, 0.95f );
}

// ---- depth pyramid

// Size of a level for a view this wide or high: every level covers the view.
inline int LevelExtent( int viewExtent, int level ) {
	return ( viewExtent + ( 1 << level ) - 1 ) >> level;
}

// The allocation behind a view: whole coarsest texels.
inline int PyramidExtent( int extent ) {
	const int block = 1 << SURFACE_DEPTH_MIPS;
	return ( extent + block - 1 ) / block * block;
}

// One coarser texel from four view depths (negative: no surface). The depths
// are averaged as reciprocals, which is exact for a plane at the block's
// centre, over the texels that belong to the nearest surface: the weight falls
// to zero at radius from it, so an edge keeps its foreground instead of
// growing a slope that occludes both sides.
inline float FilterDepthBlock( const float depths[4], float radius ) {
	float nearest = -1.0f;
	for ( int i = 0; i < 4; i++ ) {
		if ( depths[i] > 0.0f && ( nearest < 0.0f || depths[i] < nearest ) ) {
			nearest = depths[i];
		}
	}
	if ( nearest < 0.0f ) {
		return -1.0f;
	}
	const float scale = 1.0f / ( radius > 1.0e-3f ? radius : 1.0e-3f );
	float total = 0.0f;
	float weightSum = 0.0f;
	for ( int i = 0; i < 4; i++ ) {
		if ( depths[i] > 0.0f ) {
			const float weight = Clamp( 1.0f - ( depths[i] - nearest ) * scale, 0.0f, 1.0f );
			total += weight / depths[i];
			weightSum += weight;
		}
	}
	return weightSum / total;
}

// The level a horizon sample this many view pixels from its centre reads.
inline int SampleLevel( float pixels, float bias, int maxLevel ) {
	const float level = std::floor( std::log( pixels > 1.0f ? pixels : 1.0f ) / std::log( 2.0f ) - bias );
	return (int)Clamp( level, 0.0f, (float)maxLevel );
}

// ---- occlusion and bent normal

// The cosine-weighted visible arc of one side of a slice, from the view
// direction out to horizon angle h, with the normal at angle n in the slice.
inline float IntegrateArc( float h, float n ) {
	return 0.25f * ( -std::cos( 2.0f * h - n ) + std::cos( n ) + 2.0f * h * std::sin( n ) );
}

// The visible directions of the same arc, each weighted by its solid angle: x
// along the slice's screen-plane axis, y along the view direction. h is
// negative on the far side of the slice.
inline void IntegrateDirections( float h, float &alongSlice, float &alongView ) {
	const float sine = std::fabs( std::sin( h ) );
	alongSlice = ( h < 0.0f ? -0.5f : 0.5f ) * ( std::fabs( h ) - sine * std::cos( h ) );
	alongView = 0.5f * sine * sine;
}

// What a surface sees of its cosine-weighted hemisphere over an open plane.
inline float OpenVisibility( const float normal[3], const float plane[3] ) {
	return 0.5f + 0.5f * Dot( normal, plane );
}

// An occlusion texel fits what occluders take from the open half space over
// its plane to first order: `directions` is the change of the mean visible
// direction over the sphere, a quarter of the plane's normal when open, and
// `rest` what remains of the visibility the texel's own normal lost. Both are
// zero over an open plane however it is turned, and linear, so texels average
// without regard to their normals and planes.
struct occlusionTexel_t {
	float	rest;
	float	directions[3];
};

inline float SurfaceVisibility( const occlusionTexel_t &texel, const float normal[3], const float plane[3] ) {
	return Clamp( OpenVisibility( normal, plane ) + texel.rest + 2.0f * Dot( texel.directions, normal ), 0.0f, 1.0f );
}

// The cosine-weighted mean direction of the same fit.
inline void BentNormal( const occlusionTexel_t &texel, const float normal[3], const float plane[3], float out[3] ) {
	const float directions[3] = { 0.25f * plane[0] + texel.directions[0], 0.25f * plane[1] + texel.directions[1],
		0.25f * plane[2] + texel.directions[2] };
	const float along = ( 0.5f + texel.rest ) * ( 2.0f / 3.0f ) + 0.75f * Dot( directions, normal );
	for ( int c = 0; c < 3; c++ ) {
		out[c] = normal[c] * along + 0.75f * directions[c];
	}
	Normalize( out );
}

// ---- history

// Whether last frame's texel shows the surface the reprojected pixel shows.
inline bool HistoryMatches( float historyDepth, float expectedDepth, float depthSlope, float normalCosine ) {
	const float tolerance = ( expectedDepth * 0.01f > 0.5f ? expectedDepth * 0.01f : 0.5f ) + depthSlope;
	return historyDepth > 0.0f && std::fabs( historyDepth - expectedDepth ) < tolerance && normalCosine > 0.5f;
}

// Weight of the current frame after `length` accumulated ones.
inline float CurrentFrameWeight( float length, float maxFrames ) {
	const float frames = length + 1.0f < maxFrames ? length + 1.0f : maxFrames;
	return 1.0f / ( frames > 1.0f ? frames : 1.0f );
}

// ---- reflections

// r_screenReflectionIntensity at which a reflection is as strong as its
// surface's Fresnel term says.
static const float	SURFACE_REFLECTION_UNIT_INTENSITY = 0.35f;
// March steps per r_screenReflectionSteps; the shader's loop ends at 64.
static const int	SURFACE_REFLECTION_STEP_SCALE = 4;
static const float	SURFACE_REFLECTION_MAX_BLUR = 12.0f;	// texels either way
static const int	SURFACE_REFLECTION_BLUR_TAPS = 6;		// either way

inline float SmoothStep( float low, float high, float value ) {
	const float t = Clamp( ( value - low ) / ( high > low ? high - low : 1.0e-6f ), 0.0f, 1.0f );
	return t * t * ( 3.0f - 2.0f * t );
}

// Schlick's approximation; a rough surface gains less at grazing angles.
inline float FresnelReflectance( float metalness, float roughness, float cosine ) {
	const float facing = 0.04f + 0.92f * Clamp( metalness, 0.0f, 1.0f );
	const float grazing = 1.0f - roughness > facing ? 1.0f - roughness : facing;
	const float away = 1.0f - Clamp( cosine, 0.0f, 1.0f );
	return facing + ( grazing - facing ) * away * away * away * away * away;
}

// 1 on a glossy surface, 0 from maxRoughness on: those trace no ray.
inline float GlossWeight( float roughness, float maxRoughness ) {
	return 1.0f - SmoothStep( maxRoughness * 0.6f, maxRoughness, roughness );
}

// How far the reflection of something hitDistance behind its surface spreads
// on screen, in view pixels: the width of the surface's lobe there, seen from
// viewDepth + hitDistance away.
inline float ReflectionSpread( float roughness, float hitDistance, float viewDepth, float pixelsPerUnit ) {
	const float total = viewDepth + hitDistance;
	return 1.4f * roughness * roughness * hitDistance * pixelsPerUnit / ( total > 1.0f ? total : 1.0f );
}

// ---- uniforms, std140: the Vulkan block and the OpenGL uniforms share names

struct occlusionBlock_t {
	float	projection[4];			// 1/P0, 1/P5, P8, P9
	float	depthInfo[4];			// view z = y / ( depth + x ); z fade distance, w pixels per unit at depth 1
	float	params[4];				// radius, sample count, kernel (2 GTAO, 3 reference), depth pyramid levels
	float	viewInfo[4];			// view size, occlusion target size
	float	sourceInfo[4];			// view origin in the framebuffer, depth copy height when its rows run down, view pixels per occlusion texel
	float	bentInfo[4];			// bent-normal strength, multi-bounce albedo, classic-only depth (1 present, -1 one factor for the whole frame), level bias
	float	frameInfo[4];			// pattern turn, history usable, most history frames, surface depth may disagree
	float	filterInfo[4];			// filter axis, debug view (negative: drawn with rows running down), surface buffer height when its rows run down
	float	viewToWorld[3][4];		// rows
	float	reproject[3][4];		// rows: this view to the last one
	float	previousProjection[4];	// as projection, last frame
};
static_assert( sizeof( occlusionBlock_t ) == 240, "the occlusion block must fit one 256-byte uniform slice" );

struct reflectionBlock_t {
	float	projection[4];			// 1/P0, 1/P5, P8, P9
	float	viewInfo[4];			// view size, reflection target size
	float	sourceInfo[4];			// view origin in the framebuffer, surface buffer height when its rows run down, view pixels per texel
	float	sceneInfo[4];			// 1 / size of the scene copy; decal mask: 0 none, 1 rows run up, else minus its height; 1 when it covers the target, not the view
	float	march[4];				// farthest hit, steps, depth pyramid levels, pixels per unit at depth 1
	float	material[4];			// strength, roughness from which nothing reflects, room cube levels above the first (negative: no cube), 0
	float	frameInfo[4];			// pattern turn, history usable, most history frames, surface depth may disagree
	float	passInfo[4];			// filter axis, or where the view starts in the scene target; 1 when that target's rows run down; 1 shows the reflections alone
	float	viewToWorld[3][4];		// rows
	float	reproject[3][4];		// rows: this view to the last one
	float	previousProjection[4];
};
static_assert( sizeof( reflectionBlock_t ) == 240, "the reflection block must fit one 256-byte uniform slice" );

struct surfaceBlock_t {
	float	bumpMatrix[2][4];		// first normal map: s, t rows
	float	blendBumpMatrix[2][4];	// second normal map
	float	specularMatrix[2][4];
	float	alphaMatrix[2][4];
	float	normalInfo[4];			// encoding and scale of each normal map
	float	response[4];			// roughness and metalness of each layer
	float	specularColor[4];		// classic specular tint; w: how far the specular texel lowers the roughness
	float	layerInfo[4];			// vertex blend (0 none, 1 red weighs the first layer, 2 the second), data flags, surface kind, 0
	float	alphaInfo[4];			// test (0 none, 1 greater, -1 less, 2 equal, 3 not less), reference, scale, 0
};
static_assert( sizeof( surfaceBlock_t ) == 208, "the surface block must fit one 256-byte uniform slice" );

// Data flags of layerInfo[1]: how the response is stored in textures.
static const int SURFACE_DATA_PACKED = 1;			// green roughness, blue metalness
static const int SURFACE_DATA_METALLIC = 2;			// separate metalness map
static const int SURFACE_DATA_ROUGHNESS = 4;		// separate roughness map
static const int SURFACE_DATA_LAYER_PACKED = 8;		// the second layer has a packed map

// ---- memory

inline int ScaledExtent( int extent, bool half ) {
	return half ? ( extent + 1 ) / 2 : extent;
}

// The passes one view keeps images for.
struct surfaceUse_t {
	bool	ownDepth;
	bool	occlusion;
	bool	halfOcclusion;
	int		occlusionHistories;		// one per eye that keeps any
	bool	reflection;
	bool	halfReflection;
	int		reflectionHistories;
};

// Bytes of every image the surface path owns for targets of this size.
inline size_t MemoryEstimate( int targetWidth, int targetHeight, const surfaceUse_t &use ) {
	size_t bytes = (size_t)targetWidth * targetHeight * 8;	// surface buffer
	if ( use.ownDepth ) {
		bytes += (size_t)targetWidth * targetHeight * 4;
	}
	const int width = PyramidExtent( targetWidth );
	const int height = PyramidExtent( targetHeight );
	for ( int level = 0; level <= SURFACE_DEPTH_MIPS; level++ ) {
		bytes += (size_t)( width >> level ) * ( height >> level ) * 4;
	}
	// Occlusion draws through two images, reflections through four; a history
	// is four more.
	if ( use.occlusion ) {
		bytes += (size_t)ScaledExtent( targetWidth, use.halfOcclusion ) * ScaledExtent( targetHeight, use.halfOcclusion )
			* 8 * ( 2 + 4 * use.occlusionHistories );
	}
	if ( use.reflection ) {
		bytes += (size_t)ScaledExtent( targetWidth, use.halfReflection ) * ScaledExtent( targetHeight, use.halfReflection )
			* 8 * ( 4 + 4 * use.reflectionHistories );
	}
	return bytes;
}

} // namespace surface_buffer
} // namespace openq4

#endif
