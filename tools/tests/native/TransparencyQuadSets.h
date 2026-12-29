// Copyright (C) 2026 DarkMatter Productions
//

#ifndef __TRANSPARENCY_QUAD_SETS_H__
#define __TRANSPARENCY_QUAD_SETS_H__

// Repeatable primitive sets for the transparency batching test and benchmark.
// Every value comes from a fixed seed, so all platforms build the same input.

#include "src/renderer/TransparencyBatchCore.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

namespace transparencySets {

using openq4::transparency::InputPrimitive_t;

struct Random_t {
	uint32_t	state;

	explicit Random_t( uint32_t seed ) : state( seed ? seed : 1u ) {}

	uint32_t Next() {
		state ^= state << 13;
		state ^= state >> 17;
		state ^= state << 5;
		return state;
	}
	float Range( float lo, float hi ) {
		return lo + ( hi - lo ) * ( static_cast<float>( Next() >> 8 ) * ( 1.0f / 16777216.0f ) );
	}
	int Below( int n ) {
		return static_cast<int>( Next() % static_cast<uint32_t>( n ) );
	}
};

// Camera at the origin looking down -Z with a 106 degree horizontal view at 16:9.
inline void BuildCamera( float worldView[16], float worldViewProj[16] ) {
	std::memset( worldView, 0, 16 * sizeof( float ) );
	worldView[0] = worldView[5] = worldView[10] = worldView[15] = 1.0f;
	std::memset( worldViewProj, 0, 16 * sizeof( float ) );
	worldViewProj[0] = 0.75f;
	worldViewProj[5] = 1.3333334f;
	worldViewProj[10] = -0.999f;
	worldViewProj[11] = -1.0f;
	worldViewProj[14] = -6.0f;
}

// A camera-facing sprite with half-size extent, rolled by ( rollX, rollY ).
inline InputPrimitive_t MakeSprite( float x, float y, float z, float extent, float rollX, float rollY,
		uint32_t stateIndex, uint32_t surf, uint32_t prim, bool emissive, int alpha ) {
	using namespace openq4::transparency;
	InputPrimitive_t p = {};
	p.stateKey = 0x9000u + stateIndex;
	p.stateIndex = stateIndex;
	p.sourceSurfIndex = surf;
	p.sourcePrimIndex = prim;
	p.stream = emissive ? STREAM_EMISSIVE : STREAM_ABSORBING;
	p.vertCount = 4;
	p.fadeMode = emissive ? FADE_RGB : FADE_ALPHA;
	p.avgAlpha = static_cast<float>( alpha ) / 255.0f;
	const float c = rollX * extent;
	const float s = rollY * extent;
	const float ox[4] = { -c + s, c + s, c - s, -c - s };
	const float oy[4] = { -s - c, s - c, s + c, -s + c };
	for ( int i = 0; i < 4; ++i ) {
		BatchVertex_t &v = p.verts[i];
		v.xyz[0] = x + ox[i];
		v.xyz[1] = y + oy[i];
		v.xyz[2] = z;
		v.st[0] = ( i == 1 || i == 2 ) ? 1.0f : 0.0f;
		v.st[1] = ( i >= 2 ) ? 1.0f : 0.0f;
		v.normal[2] = 1.0f;
		v.tangent0[0] = 1.0f;
		v.tangent1[1] = 1.0f;
		v.color[0] = 200;
		v.color[1] = 180;
		v.color[2] = 160;
		v.color[3] = static_cast<uint8_t>( alpha );
	}
	return p;
}

// Clusters of rolled sprites, as particle emitters produce them: each emitter
// has one material and splits into surfaces of 24 to 53 sprites. Two emitters
// in three are smoke, the third is emissive.
struct EmitterSet_t {
	uint32_t	seed;
	int			emitters;
	int			sprites;
	float		minDist;
	float		maxDist;
	float		minExtent;
	float		maxExtent;
	float		spread;
};

inline std::vector<InputPrimitive_t> MakeEmitters( const EmitterSet_t &set ) {
	Random_t rnd( set.seed );
	std::vector<InputPrimitive_t> prims;
	prims.reserve( static_cast<size_t>( set.sprites ) );
	int left = set.sprites;
	for ( int e = 0; e < set.emitters; ++e ) {
		const int count = ( e + 1 == set.emitters ) ? left : set.sprites / set.emitters;
		left -= count;
		const float dist = rnd.Range( set.minDist, set.maxDist );
		const float x = rnd.Range( -0.95f, 0.95f ) * dist;
		const float y = rnd.Range( -0.35f, 0.35f ) * dist;
		const float extent = rnd.Range( set.minExtent, set.maxExtent );
		const bool emissive = ( e % 3 ) == 2;
		const uint32_t state = static_cast<uint32_t>( e % 7 ) * 2u + ( emissive ? 1u : 0u );
		const int perSurf = 24 + rnd.Below( 30 );
		for ( int i = 0; i < count; ++i ) {
			// a unit roll without trigonometry, which differs between C libraries
			const float t = rnd.Range( -1.0f, 1.0f );
			const float d = 1.0f + t * t;
			const float size = extent * rnd.Range( 0.5f, 1.4f );
			const float px = x + rnd.Range( -set.spread, set.spread );
			const float py = y + rnd.Range( -set.spread, set.spread * 1.6f );
			const float pz = -( dist + rnd.Range( -set.spread, set.spread ) );
			prims.push_back( MakeSprite( px, py, pz, size, ( 1.0f - t * t ) / d, 2.0f * t / d, state,
				static_cast<uint32_t>( e * 8 + i / perSurf ), static_cast<uint32_t>( i % perSurf ),
				emissive, 40 + rnd.Below( 180 ) ) );
		}
	}
	return prims;
}

// Everything the core has to survive: tilted and bent quads, triangles, slivers,
// quads around the camera plane, coplanar copies and non-finite corners.
inline std::vector<InputPrimitive_t> MakeHostile( uint32_t seed, int count ) {
	using namespace openq4::transparency;
	Random_t rnd( seed );
	std::vector<InputPrimitive_t> prims;
	for ( int k = 0; k < count; ++k ) {
		const float dist = rnd.Range( -50.0f, 700.0f );
		const float extent = ( rnd.Below( 4 ) != 0 ) ? rnd.Range( 1.0f, 150.0f ) : rnd.Range( 100.0f, 1500.0f );
		const float reach = std::fabs( dist );
		const float t = rnd.Range( -1.0f, 1.0f );
		const float d = 1.0f + t * t;
		const float x = rnd.Range( -1.0f, 1.0f ) * reach;
		const float y = rnd.Range( -0.7f, 0.7f ) * reach;
		const uint32_t state = static_cast<uint32_t>( rnd.Below( 9 ) );
		const bool emissive = rnd.Below( 2 ) != 0;
		InputPrimitive_t p = MakeSprite( x, y, -dist, extent, ( 1.0f - t * t ) / d, 2.0f * t / d, state,
			static_cast<uint32_t>( k / 13 ), static_cast<uint32_t>( k % 13 ), emissive, rnd.Below( 256 ) );
		const float bend = ( rnd.Below( 2 ) != 0 ) ? 1.0f : 0.1f;
		for ( int v = 0; v < 4; ++v ) {
			p.verts[v].xyz[2] += rnd.Range( -1.0f, 1.0f ) * extent * bend;
			p.verts[v].xyz[0] += rnd.Range( -0.4f, 0.4f ) * extent;
		}
		p.vertCount = ( rnd.Below( 4 ) == 0 ) ? 3u : 4u;
		p.fadeMode = static_cast<TransparencyFadeMode_t>( rnd.Below( 4 ) );
		if ( rnd.Below( 97 ) == 0 ) {
			p.verts[rnd.Below( 4 )].xyz[rnd.Below( 3 )] = ( rnd.Below( 2 ) != 0 ) ? HUGE_VALF : std::nanf( "" );
		}
		if ( !prims.empty() && rnd.Below( 11 ) == 0 ) {
			std::memcpy( p.verts, prims.back().verts, sizeof( p.verts ) );
		}
		prims.push_back( p );
	}
	if ( rnd.Below( 2 ) != 0 ) {
		for ( int k = count; k > 1; --k ) {
			std::swap( prims[static_cast<size_t>( k - 1 )], prims[static_cast<size_t>( rnd.Below( k ) )] );
		}
	}
	return prims;
}

// A wall of opaque smoke in depth planes it shares with emissive sprites, dense
// enough to reach the opacity cutoff.
inline std::vector<InputPrimitive_t> MakeOpaqueWall( uint32_t seed, int count ) {
	Random_t rnd( seed );
	std::vector<InputPrimitive_t> prims;
	for ( int k = 0; k < count; ++k ) {
		const float dist = 200.0f + 20.0f * static_cast<float>( rnd.Below( 30 ) );
		const bool emissive = rnd.Below( 3 ) == 0;
		const float extent = emissive ? rnd.Range( 20.0f, 200.0f ) : rnd.Range( 200.0f, 900.0f );
		const float t = ( rnd.Below( 2 ) != 0 ) ? 0.0f : rnd.Range( -1.0f, 1.0f );
		const float d = 1.0f + t * t;
		const float x = rnd.Range( -0.5f, 0.5f ) * dist;
		const float y = rnd.Range( -0.3f, 0.3f ) * dist;
		const uint32_t state = static_cast<uint32_t>( rnd.Below( 5 ) );
		prims.push_back( MakeSprite( x, y, -dist, extent, ( 1.0f - t * t ) / d, 2.0f * t / d, state,
			static_cast<uint32_t>( k / 13 ), static_cast<uint32_t>( k % 13 ), emissive, 225 + rnd.Below( 31 ) ) );
	}
	return prims;
}

} // namespace transparencySets

#endif /* !__TRANSPARENCY_QUAD_SETS_H__ */
