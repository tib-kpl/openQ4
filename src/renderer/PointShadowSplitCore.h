// Copyright (C) 2026 DarkMatter Productions
//

#ifndef __POINT_SHADOW_SPLIT_CORE_H__
#define __POINT_SHADOW_SPLIT_CORE_H__

/*
===============================================================================

	Point-shadow cube split and per-face cache invalidation.

	Backend-neutral, header-only policy shared by OpenGL and Vulkan:
	- A light whose static casters are resident can leave that cube where it is
	  and draw only its live casters into a second, movers-only cube. Receivers
	  then keep the nearer of the two depths. The movers cube may be one or two
	  power-of-two tiers smaller; its filter radius stays the same number of its
	  own texels and its texel depth bias grows with the texel.
	- The directions the live casters can shadow are bounded by a few cones from
	  the light, so a receiver outside them never reads the movers cube.
	- A resident cube remembers which static casters reach each face. When the
	  set changes, only the faces whose set changed are rendered again.

===============================================================================
*/

#include <cmath>

static const int POINT_SHADOW_CUBE_FACES = 6;
static const int POINT_SHADOW_ALL_FACES = ( 1 << POINT_SHADOW_CUBE_FACES ) - 1;
static const int POINT_SHADOW_SPLIT_MAX_TIER_STEP = 2;
static const int POINT_SHADOW_SPLIT_MIN_FACE_SIZE = 128;

// Why a light with live casters over a resident cube was composed into a copy
// instead of split. Reported by name; the light is shadowed the same way.
typedef enum {
	POINT_SHADOW_SPLIT_OK = 0,
	POINT_SHADOW_SPLIT_DISABLED,		// r_shadowMapPointSplit 0
	POINT_SHADOW_SPLIT_DEBUG_VIEW,		// a debug mode or the overlay shows one cube
	POINT_SHADOW_SPLIT_COMPARE,			// the receivers decode packed colour depth
	POINT_SHADOW_SPLIT_CLUSTERED,		// clustered records name one cube per pass
	POINT_SHADOW_SPLIT_SHARED_DOMAIN,	// the sealed shared stream describes one cube per pass
	POINT_SHADOW_SPLIT_TRANSLUCENT,		// translucent moments need the ordinary receiver
	POINT_SHADOW_SPLIT_PROGRAM,			// a split receiver program or pipeline is missing
	POINT_SHADOW_SPLIT_RESOURCES,		// no movers cube, descriptor or render
	POINT_SHADOW_SPLIT_REASON_COUNT
} pointShadowSplitReason_t;

static inline const char *PointShadowSplit_ReasonName( int reason ) {
	switch ( reason ) {
	case POINT_SHADOW_SPLIT_OK:
		return "split";
	case POINT_SHADOW_SPLIT_DISABLED:
		return "disabled";
	case POINT_SHADOW_SPLIT_DEBUG_VIEW:
		return "debugView";
	case POINT_SHADOW_SPLIT_COMPARE:
		return "noDepthCompare";
	case POINT_SHADOW_SPLIT_CLUSTERED:
		return "clustered";
	case POINT_SHADOW_SPLIT_SHARED_DOMAIN:
		return "sharedDomain";
	case POINT_SHADOW_SPLIT_TRANSLUCENT:
		return "translucent";
	case POINT_SHADOW_SPLIT_PROGRAM:
		return "program";
	case POINT_SHADOW_SPLIT_RESOURCES:
		return "resources";
	default:
		return "unknown";
	}
}

// The movers cube's face size: the static size, or one or two tiers below it.
// Never larger than the static cube and never below the smallest tier.
static inline int PointShadowSplit_MoversSize( int staticSize, int tierStep ) {
	int size = staticSize > 0 ? staticSize : 0;
	int step = tierStep < 0 ? 0
		: ( tierStep > POINT_SHADOW_SPLIT_MAX_TIER_STEP ? POINT_SHADOW_SPLIT_MAX_TIER_STEP : tierStep );
	while ( step > 0 && size / 2 >= POINT_SHADOW_SPLIT_MIN_FACE_SIZE ) {
		size /= 2;
		--step;
	}
	return size;
}

typedef struct pointShadowSplitReceiver_s {
	float	texelScale;		// edge of one movers texel on a face spanning [-1, 1]
	float	texelBias;		// receiver depth bias of one movers texel
	bool	ownKernel;		// the movers cube is filtered by itself, on its own texels
} pointShadowSplitReceiver_t;

// What the receiver filters the movers cube with. texelBiasScale is the depth
// bias in texels, as the light's receiver settings give it for a cube of
// moversSize, so a wider texel takes a wider bias within the same world cap.
static inline pointShadowSplitReceiver_t PointShadowSplit_Receiver(
		float texelBiasScale, int staticSize, int moversSize ) {
	pointShadowSplitReceiver_t receiver;
	const int safeMovers = moversSize > 0 ? moversSize : ( staticSize > 0 ? staticSize : 1 );
	receiver.texelScale = 2.0f / static_cast<float>( safeMovers );
	receiver.texelBias = texelBiasScale / static_cast<float>( safeMovers );
	receiver.ownKernel = safeMovers != staticSize;
	return receiver;
}

// The kernels of glprogs/shadow_point_interaction.fs, by the number it knows
// each by as OPENQ4_POINT_SHADOW_KERNEL. Tap kernels are named by their count.
static const int POINT_SHADOW_KERNEL_SINGLE = 1;
static const int POINT_SHADOW_KERNEL_GRID = 2;
static const int POINT_SHADOW_KERNEL_VOGEL = 100;

// The one kernel that program runs for these filter settings, chosen as its
// uniforms choose it.
static inline int PointShadowSplit_FilterKernel( int filterMode, int filterTaps, float filterRadius ) {
	if ( !( filterRadius > 0.0f ) || filterTaps <= 1 ) {
		return POINT_SHADOW_KERNEL_SINGLE;
	}
	if ( filterMode >= 2 ) {
		return POINT_SHADOW_KERNEL_VOGEL;
	}
	if ( filterTaps <= 5 ) {
		return 5;
	}
	if ( filterTaps > 9 ) {
		return 13;
	}
	return filterMode <= 0 && filterRadius > 0.99f && filterRadius < 1.01f ? POINT_SHADOW_KERNEL_GRID : 9;
}

// Radians a receiver's filter can reach from its own direction: the radius,
// two texels of the grid kernel past it and the bilinear footprint. One texel
// spans at most texelScale radians, at the centre of a face.
static inline float PointShadowSplit_FilterReach( float filterRadius, float texelScale ) {
	const float radius = std::isfinite( static_cast<double>( filterRadius ) ) && filterRadius > 0.0f
		? filterRadius : 0.0f;
	const float texel = std::isfinite( static_cast<double>( texelScale ) ) && texelScale > 0.0f
		? texelScale : 0.0f;
	return texel * ( radius + 4.0f );
}

// A cone of directions from the light. Half a turn or more is every direction.
typedef struct pointShadowCone_s {
	float	axis[3];
	float	halfAngle;		// radians
} pointShadowCone_t;

static const float POINT_SHADOW_CONE_PI = 3.14159265358979f;

static inline pointShadowCone_t PointShadowCone_Full( void ) {
	const pointShadowCone_t cone = { { 1.0f, 0.0f, 0.0f }, POINT_SHADOW_CONE_PI };
	return cone;
}

static inline bool PointShadowCone_IsFull( const pointShadowCone_t &cone ) {
	return !( cone.halfAngle < POINT_SHADOW_CONE_PI );
}

// The part of all directions the cone holds, 0 to 1.
static inline double PointShadowCone_Share( const pointShadowCone_t &cone ) {
	return PointShadowCone_IsFull( cone ) ? 1.0 : 0.5 - 0.5 * std::cos( static_cast<double>( cone.halfAngle ) );
}

// The directions a box covers, given its centre relative to the light and its
// half extents. A cone under a quarter turn is convex, so one that holds the
// corners holds the box. A box around or beside the light, or a value that is
// not a number, covers all.
static inline pointShadowCone_t PointShadowCone_FromBox( const double center[3], const double extent[3] ) {
	const double distance = std::sqrt( center[0] * center[0] + center[1] * center[1] + center[2] * center[2] );
	if ( !std::isfinite( distance ) || !( distance > 0.0 ) ) {
		return PointShadowCone_Full();
	}
	double least = 1.0;
	for ( int corner = 0; corner < 8; ++corner ) {
		double along = 0.0;
		double square = 0.0;
		for ( int i = 0; i < 3; ++i ) {
			const double point = center[i] + ( ( corner >> i ) & 1 ? extent[i] : -extent[i] );
			along += point * center[i];
			square += point * point;
		}
		const double cosine = along / ( distance * std::sqrt( square ) );
		if ( !( cosine > 1.0e-3 ) ) {
			return PointShadowCone_Full();
		}
		least = cosine < least ? cosine : least;
	}
	pointShadowCone_t cone;
	for ( int i = 0; i < 3; ++i ) {
		cone.axis[i] = static_cast<float>( center[i] / distance );
	}
	cone.halfAngle = static_cast<float>( std::acos( least ) );
	return cone;
}

// The smallest cone around two others.
static inline pointShadowCone_t PointShadowCone_Merge( const pointShadowCone_t &a, const pointShadowCone_t &b ) {
	if ( PointShadowCone_IsFull( a ) || PointShadowCone_IsFull( b ) ) {
		return PointShadowCone_Full();
	}
	const pointShadowCone_t &wide = a.halfAngle >= b.halfAngle ? a : b;
	const pointShadowCone_t &narrow = a.halfAngle >= b.halfAngle ? b : a;
	double cosine = static_cast<double>( wide.axis[0] ) * narrow.axis[0]
		+ static_cast<double>( wide.axis[1] ) * narrow.axis[1] + static_cast<double>( wide.axis[2] ) * narrow.axis[2];
	cosine = cosine < -1.0 ? -1.0 : ( cosine > 1.0 ? 1.0 : cosine );
	const double between = std::acos( cosine );
	if ( between + narrow.halfAngle <= wide.halfAngle ) {
		return wide;
	}
	const double merged = ( between + narrow.halfAngle + wide.halfAngle ) * 0.5;
	const double sine = std::sin( between );
	pointShadowCone_t cone = wide;
	if ( merged >= POINT_SHADOW_CONE_PI ) {
		return PointShadowCone_Full();
	}
	if ( sine < 1.0e-4 ) {
		// The axis between opposite directions is undefined; between nearly
		// equal ones it hardly turns.
		if ( between > 1.0 ) {
			return PointShadowCone_Full();
		}
		cone.halfAngle = static_cast<float>( between + narrow.halfAngle );
		return cone;
	}
	// turn the wide axis toward the narrow one until both far edges are covered
	const double turn = merged - wide.halfAngle;
	const double keep = std::sin( between - turn ) / sine;
	const double take = std::sin( turn ) / sine;
	double axis[3];
	double length = 0.0;
	for ( int i = 0; i < 3; ++i ) {
		axis[i] = wide.axis[i] * keep + narrow.axis[i] * take;
		length += axis[i] * axis[i];
	}
	length = std::sqrt( length );
	if ( !( length > 1.0e-6 ) ) {
		return PointShadowCone_Full();
	}
	for ( int i = 0; i < 3; ++i ) {
		cone.axis[i] = static_cast<float>( axis[i] / length );
	}
	cone.halfAngle = static_cast<float>( merged );
	return cone;
}

// What a merge adds to the directions the two cones hold apart. Not above
// zero, one cone is no worse than two.
static inline double PointShadowCone_MergeGrowth( const pointShadowCone_t &a, const pointShadowCone_t &b ) {
	return PointShadowCone_Share( PointShadowCone_Merge( a, b ) ) - PointShadowCone_Share( a ) - PointShadowCone_Share( b );
}

// The directions a light's live casters can shadow, in no more cones than a
// receiver tests at once. Casters far apart keep cones of their own, so the
// receivers between them read one cube.
static const int POINT_SHADOW_SPLIT_CONES = 4;

typedef struct pointShadowCones_s {
	pointShadowCone_t	cone[POINT_SHADOW_SPLIT_CONES];
	int					count;
} pointShadowCones_t;

static inline void PointShadowCones_Clear( pointShadowCones_t &cones ) {
	cones.count = 0;
}

static inline void PointShadowCones_SetFull( pointShadowCones_t &cones ) {
	cones.cone[0] = PointShadowCone_Full();
	cones.count = 1;
}

static inline void PointShadowCones_Add( pointShadowCones_t &cones, pointShadowCone_t next ) {
	if ( cones.count == 1 && PointShadowCone_IsFull( cones.cone[0] ) ) {
		return;
	}
	// a merged cone may reach another one in turn
	for ( int i = 0; i < cones.count; ) {
		if ( PointShadowCone_IsFull( next ) || PointShadowCone_MergeGrowth( cones.cone[i], next ) > 0.0 ) {
			++i;
			continue;
		}
		next = PointShadowCone_Merge( cones.cone[i], next );
		cones.cone[i] = cones.cone[--cones.count];
		i = 0;
	}
	if ( !PointShadowCone_IsFull( next ) && cones.count == POINT_SHADOW_SPLIT_CONES ) {
		// One too many: join the two whose merge adds least. Index
		// cones.count stands for the new one.
		int first = 0;
		int second = cones.count;
		double least = 2.0;
		for ( int i = 0; i < cones.count; ++i ) {
			for ( int j = i + 1; j <= cones.count; ++j ) {
				const double growth = PointShadowCone_MergeGrowth( cones.cone[i], j < cones.count ? cones.cone[j] : next );
				if ( growth < least ) {
					least = growth;
					first = i;
					second = j;
				}
			}
		}
		if ( second == cones.count ) {
			next = PointShadowCone_Merge( cones.cone[first], next );
			cones.cone[first] = cones.cone[--cones.count];
		} else {
			cones.cone[first] = PointShadowCone_Merge( cones.cone[first], cones.cone[second] );
			cones.cone[second] = cones.cone[--cones.count];
			if ( PointShadowCone_IsFull( cones.cone[first] ) ) {
				next = cones.cone[first];
			}
		}
	}
	if ( PointShadowCone_IsFull( next ) ) {
		PointShadowCones_SetFull( cones );
		return;
	}
	cones.cone[cones.count++] = next;
}

// The receiver's test for all the cones together, one component a cone:
// x * packed[0] + y * packed[1] + z * packed[2] >= length * packed[3]. The
// filter's reach and a little rounding room are added. An unused component
// passes no direction.
static inline void PointShadowCones_Pack( const pointShadowCones_t &cones, float reach, float packed[4][POINT_SHADOW_SPLIT_CONES] ) {
	for ( int i = 0; i < POINT_SHADOW_SPLIT_CONES; ++i ) {
		const bool used = i < cones.count;
		for ( int axis = 0; axis < 3; ++axis ) {
			packed[axis][i] = used ? cones.cone[i].axis[axis] : 0.0f;
		}
		const float angle = used ? cones.cone[i].halfAngle + ( reach > 0.0f ? reach : 0.0f ) + 0.002f : 0.0f;
		packed[3][i] = !used ? 2.0f : ( angle >= POINT_SHADOW_CONE_PI ? -2.0f : std::cos( angle ) );
	}
}

// The static casters that reach each face of a point light's cube. Hashes are
// added, so the order casters arrive in does not matter, and a caster that
// moves, leaves or is removed changes exactly the faces it reached before and
// reaches now. A face is an exact 90 degree view with no border of its own (a
// filter that crosses a seam reads the neighbouring face), so a caster outside
// a face's pyramid cannot change it.
typedef struct pointShadowFaceKeys_s {
	unsigned int	sum[POINT_SHADOW_CUBE_FACES];
	int				count[POINT_SHADOW_CUBE_FACES];
} pointShadowFaceKeys_t;

static inline void PointShadowFaceKeys_Add( pointShadowFaceKeys_t &keys, int face, unsigned int casterHash ) {
	if ( face >= 0 && face < POINT_SHADOW_CUBE_FACES ) {
		keys.sum[face] += casterHash;
		keys.count[face]++;
	}
}

static inline void PointShadowFaceKeys_Combine( const pointShadowFaceKeys_t &a,
		const pointShadowFaceKeys_t &b, pointShadowFaceKeys_t &out ) {
	for ( int face = 0; face < POINT_SHADOW_CUBE_FACES; ++face ) {
		const unsigned int sum = a.sum[face] + b.sum[face];
		const int count = a.count[face] + b.count[face];
		out.sum[face] = sum;
		out.count[face] = count;
	}
}

// The casters of one ownership's map: a light's first set is in both maps, its
// second in the GLOBAL one alone. False when the sets do not name every static
// caster of the light. They are recorded only while the option is on, and a
// back end on its own thread can see it change after that: an unrecorded face
// would pass for one no caster reaches.
static inline bool PointShadowFaceKeys_ForMap( const pointShadowFaceKeys_t lightKeys[2], int keyedCasters,
		int staticCasters, bool globalMap, pointShadowFaceKeys_t &out ) {
	out = lightKeys[0];
	if ( globalMap ) {
		PointShadowFaceKeys_Combine( out, lightKeys[1], out );
	}
	return keyedCasters == staticCasters;
}

// The faces to render again. Anything but a changed caster set (the light, the
// size, the formats, a cube that was never keyed) leaves no face usable.
static inline int PointShadowFaceKeys_DirtyMask( bool usable,
		const pointShadowFaceKeys_t &resident, const pointShadowFaceKeys_t &wanted ) {
	if ( !usable ) {
		return POINT_SHADOW_ALL_FACES;
	}
	int mask = 0;
	for ( int face = 0; face < POINT_SHADOW_CUBE_FACES; ++face ) {
		if ( resident.sum[face] != wanted.sum[face] || resident.count[face] != wanted.count[face] ) {
			mask |= 1 << face;
		}
	}
	return mask;
}

static inline int PointShadowFaceMask_Count( int mask ) {
	int count = 0;
	for ( int face = 0; face < POINT_SHADOW_CUBE_FACES; ++face ) {
		count += ( mask >> face ) & 1;
	}
	return count;
}

#endif /* !__POINT_SHADOW_SPLIT_CORE_H__ */
