// Copyright (C) 2026 DarkMatter Productions
//

#ifndef __OCCLUSION_CULLING_CORE_H__
#define __OCCLUSION_CULLING_CORE_H__

/*
===============================================================================

	Occlusion of boxes by static world geometry, without a depth buffer.

	The world's opaque triangles are welded into one oriented mesh whose edges
	know the triangles on their other side. A query takes the cone of directions
	in which the eye could see a box, starts from a triangle inside that cone and
	floods across every edge that may cross it. When no unpaired edge crosses the
	cone, the signed number of sheets (front-facing minus back-facing) over it is
	the same in every direction, so counting it along one direction proves all of
	them. One or more means that each direction meets a front-facing triangle of
	the flood, and every such triangle has been checked to lie in front of the
	box.

	The proof is about the geometry itself, so it does not depend on a sampling
	resolution: a gap of any width between two occluders has open edges along it
	and defeats the proof. Every doubtful case answers "not hidden".

	Nothing here depends on the renderer, so the native test runs it directly.

===============================================================================
*/

#include <math.h>
#include <stdint.h>
#include <string.h>

#include <algorithm>
#include <vector>

#if defined( __SSE2__ ) || defined( _M_X64 ) || ( defined( _M_IX86_FP ) && _M_IX86_FP >= 2 )
	#define OPENQ4_OCCLUSION_SSE2 1
	#include <emmintrin.h>
#elif defined( __ARM_NEON ) || defined( __ARM_NEON__ ) || defined( _M_ARM64 )
	#define OPENQ4_OCCLUSION_NEON 1
	#include <arm_neon.h>
#endif

namespace openq4 {
namespace occlusion {

static constexpr int OCC_MAX_MESH_TRIS = 1 << 19;
static constexpr int OCC_MAX_CONE_CORNERS = 12;
static constexpr int OCC_CONE_PLANES = 12;			// a multiple of four
static constexpr int OCC_MAX_FLOOD_TRIS = 192;
static constexpr int OCC_MAX_RAY_HITS = 8;
static constexpr int OCC_BVH_LEAF_TRIS = 4;
static constexpr int OCC_BVH_STACK = 64;

static inline float Dot3( const float *a, const float *b ) {
	return a[ 0 ] * b[ 0 ] + a[ 1 ] * b[ 1 ] + a[ 2 ] * b[ 2 ];
}

static inline void Cross3( const float *a, const float *b, float *out ) {
	out[ 0 ] = a[ 1 ] * b[ 2 ] - a[ 2 ] * b[ 1 ];
	out[ 1 ] = a[ 2 ] * b[ 0 ] - a[ 0 ] * b[ 2 ];
	out[ 2 ] = a[ 0 ] * b[ 1 ] - a[ 1 ] * b[ 0 ];
}

static inline float Length3( const float *a ) {
	return sqrtf( Dot3( a, a ) );
}

/*
===============================================================================

	Occluder mesh

===============================================================================
*/

// Vertices run counter-clockwise seen from the drawn side.
struct OccluderTri_t {
	int32_t	verts[ 3 ];
	// The next half edge ( triangle * 3 + edge ) around the same edge, or -1
	// when the triangles on that edge do not cancel out.
	int32_t	twin[ 3 ];
	float	normal[ 3 ];	// zero for a triangle without area
	float	dist;
	int32_t	surface;
};

struct OccluderNode_t {
	float	mins[ 3 ];
	int32_t	first;			// first entry of a leaf, or the left child (right is first + 1)
	float	maxs[ 3 ];
	int32_t	count;			// 0 for an inner node
};

class OccluderMesh_t {
public:
	void	Clear( void ) {
		positions.clear();
		tris.clear();
		nodes.clear();
		weldTable.clear();
		numOpenEdges = 0;
		overflowed = false;
	}

	// Drop the storage too.
	void	Free( void ) {
		*this = OccluderMesh_t();
	}

	int		NumTris( void ) const { return static_cast<int>( tris.size() ); }
	int		NumVerts( void ) const { return static_cast<int>( positions.size() / 3 ); }
	int		NumOpenEdges( void ) const { return numOpenEdges; }
	bool	Overflowed( void ) const { return overflowed; }

	size_t	MemoryUsed( void ) const {
		return positions.capacity() * sizeof( float ) + tris.capacity() * sizeof( OccluderTri_t )
			+ nodes.capacity() * sizeof( OccluderNode_t );
	}

	// Vertices weld on identical positions only: the rasterizer closes an edge
	// between two triangles for certain when both transform the same numbers.
	void	AddTriangle( const float *a, const float *b, const float *c, int surface ) {
		if ( NumTris() >= OCC_MAX_MESH_TRIS ) {
			overflowed = true;
			return;
		}
		OccluderTri_t tri;
		tri.verts[ 0 ] = WeldVertex( a );
		tri.verts[ 1 ] = WeldVertex( b );
		tri.verts[ 2 ] = WeldVertex( c );
		if ( tri.verts[ 0 ] < 0 || tri.verts[ 1 ] < 0 || tri.verts[ 2 ] < 0 ) {
			return;
		}
		// Its edges cancel each other, so it has no part in any chain.
		if ( tri.verts[ 0 ] == tri.verts[ 1 ] || tri.verts[ 1 ] == tri.verts[ 2 ] || tri.verts[ 2 ] == tri.verts[ 0 ] ) {
			return;
		}
		tri.twin[ 0 ] = tri.twin[ 1 ] = tri.twin[ 2 ] = -1;
		tri.surface = surface;
		const double ab[ 3 ] = { (double)b[ 0 ] - a[ 0 ], (double)b[ 1 ] - a[ 1 ], (double)b[ 2 ] - a[ 2 ] };
		const double ac[ 3 ] = { (double)c[ 0 ] - a[ 0 ], (double)c[ 1 ] - a[ 1 ], (double)c[ 2 ] - a[ 2 ] };
		const double n[ 3 ] = {
			ab[ 1 ] * ac[ 2 ] - ab[ 2 ] * ac[ 1 ],
			ab[ 2 ] * ac[ 0 ] - ab[ 0 ] * ac[ 2 ],
			ab[ 0 ] * ac[ 1 ] - ab[ 1 ] * ac[ 0 ] };
		const double len = sqrt( n[ 0 ] * n[ 0 ] + n[ 1 ] * n[ 1 ] + n[ 2 ] * n[ 2 ] );
		if ( len > 1.0e-6 ) {
			for ( int i = 0; i < 3; i++ ) {
				tri.normal[ i ] = static_cast<float>( n[ i ] / len );
			}
			tri.dist = static_cast<float>( ( n[ 0 ] * a[ 0 ] + n[ 1 ] * a[ 1 ] + n[ 2 ] * a[ 2 ] ) / len );
		} else {
			tri.normal[ 0 ] = tri.normal[ 1 ] = tri.normal[ 2 ] = 0.0f;
			tri.dist = 0.0f;
		}
		tris.push_back( tri );
	}

	void	Finish( void ) {
		std::vector<int32_t>().swap( weldTable );
		LinkEdges();
		BuildTree();
		positions.shrink_to_fit();
		tris.shrink_to_fit();
		nodes.shrink_to_fit();
	}

	const float *			Position( int v ) const { return &positions[ static_cast<size_t>( v ) * 3 ]; }
	const OccluderTri_t &	Tri( int t ) const { return tris[ t ]; }

	// Collect the front-facing triangles a ray meets before maxDist, nearest
	// first. Up to OCC_MAX_RAY_HITS are kept.
	int		RayHits( const float *start, const float *dir, float maxDist, int *hitTris ) const {
		if ( nodes.empty() ) {
			return 0;
		}
		float hitDist[ OCC_MAX_RAY_HITS ];
		int numHits = 0;
		float inv[ 3 ];
		for ( int i = 0; i < 3; i++ ) {
			const float d = fabsf( dir[ i ] ) > 1.0e-12f ? dir[ i ] : ( dir[ i ] < 0.0f ? -1.0e-12f : 1.0e-12f );
			inv[ i ] = 1.0f / d;
		}
		int32_t stack[ OCC_BVH_STACK ];
		int depth = 0;
		stack[ depth++ ] = 0;
		while ( depth > 0 ) {
			const OccluderNode_t &node = nodes[ stack[ --depth ] ];
			float tMin = 0.0f;
			float tMax = maxDist;
			for ( int i = 0; i < 3; i++ ) {
				const float t0 = ( node.mins[ i ] - start[ i ] ) * inv[ i ];
				const float t1 = ( node.maxs[ i ] - start[ i ] ) * inv[ i ];
				tMin = (std::max)( tMin, (std::min)( t0, t1 ) );
				tMax = (std::min)( tMax, (std::max)( t0, t1 ) );
			}
			if ( tMin > tMax * 1.0001f + 0.01f ) {
				continue;
			}
			if ( node.count == 0 ) {
				if ( depth + 2 <= OCC_BVH_STACK ) {
					stack[ depth++ ] = node.first;
					stack[ depth++ ] = node.first + 1;
				}
				continue;
			}
			for ( int i = 0; i < node.count; i++ ) {
				const int t = node.first + i;
				const OccluderTri_t &tri = tris[ t ];
				const float facing = Dot3( tri.normal, dir );
				if ( facing >= -1.0e-6f ) {
					continue;
				}
				const float hit = ( tri.dist - Dot3( tri.normal, start ) ) / facing;
				if ( hit <= 0.0f || hit >= maxDist ) {
					continue;
				}
				if ( numHits == OCC_MAX_RAY_HITS && hit >= hitDist[ numHits - 1 ] ) {
					continue;
				}
				const float p[ 3 ] = { start[ 0 ] + dir[ 0 ] * hit, start[ 1 ] + dir[ 1 ] * hit, start[ 2 ] + dir[ 2 ] * hit };
				bool inside = true;
				for ( int e = 0; e < 3 && inside; e++ ) {
					const float *v0 = Position( tri.verts[ e ] );
					const float *v1 = Position( tri.verts[ ( e + 1 ) % 3 ] );
					const float edge[ 3 ] = { v1[ 0 ] - v0[ 0 ], v1[ 1 ] - v0[ 1 ], v1[ 2 ] - v0[ 2 ] };
					const float to[ 3 ] = { p[ 0 ] - v0[ 0 ], p[ 1 ] - v0[ 1 ], p[ 2 ] - v0[ 2 ] };
					float side[ 3 ];
					Cross3( edge, to, side );
					inside = Dot3( side, tri.normal ) >= 0.0f;
				}
				if ( !inside ) {
					continue;
				}
				int slot = (std::min)( numHits, OCC_MAX_RAY_HITS - 1 );
				while ( slot > 0 && hitDist[ slot - 1 ] > hit ) {
					hitDist[ slot ] = hitDist[ slot - 1 ];
					hitTris[ slot ] = hitTris[ slot - 1 ];
					slot--;
				}
				hitDist[ slot ] = hit;
				hitTris[ slot ] = t;
				numHits = (std::min)( numHits + 1, OCC_MAX_RAY_HITS );
			}
		}
		return numHits;
	}

private:
	std::vector<float>			positions;
	std::vector<OccluderTri_t>	tris;
	std::vector<OccluderNode_t>	nodes;
	std::vector<int32_t>		weldTable;
	int							numOpenEdges = 0;
	bool						overflowed = false;

	static uint32_t HashPosition( const float *p ) {
		uint32_t bits[ 3 ];
		memcpy( bits, p, sizeof( bits ) );
		uint32_t h = bits[ 0 ] * 0x9E3779B1u;
		h = ( h ^ ( h >> 15 ) ^ bits[ 1 ] ) * 0x85EBCA77u;
		h = ( h ^ ( h >> 13 ) ^ bits[ 2 ] ) * 0xC2B2AE3Du;
		return h ^ ( h >> 16 );
	}

	int		WeldVertex( const float *in ) {
		float p[ 3 ];
		for ( int i = 0; i < 3; i++ ) {
			// a coordinate outside this range cannot be real world geometry
			if ( !( fabsf( in[ i ] ) < 1.0e6f ) ) {
				return -1;
			}
			p[ i ] = in[ i ] + 0.0f;	// one zero, not two
		}
		const int numVerts = NumVerts();
		if ( static_cast<size_t>( numVerts ) * 2 >= weldTable.size() ) {
			std::vector<int32_t> grown( std::max<size_t>( 1024, weldTable.size() * 2 ), -1 );
			for ( int v = 0; v < numVerts; v++ ) {
				size_t slot = HashPosition( Position( v ) ) & ( grown.size() - 1 );
				while ( grown[ slot ] >= 0 ) {
					slot = ( slot + 1 ) & ( grown.size() - 1 );
				}
				grown[ slot ] = v;
			}
			weldTable.swap( grown );
		}
		size_t slot = HashPosition( p ) & ( weldTable.size() - 1 );
		while ( weldTable[ slot ] >= 0 ) {
			if ( memcmp( Position( weldTable[ slot ] ), p, sizeof( p ) ) == 0 ) {
				return weldTable[ slot ];
			}
			slot = ( slot + 1 ) & ( weldTable.size() - 1 );
		}
		weldTable[ slot ] = numVerts;
		positions.insert( positions.end(), p, p + 3 );
		return numVerts;
	}

	/*
	====================
	LinkEdges

	Joins the half edges of every edge whose triangles run along it equally often
	in both directions. Such an edge adds nothing to the boundary of a set that
	holds all of its triangles, however many there are.
	====================
	*/
	void	LinkEdges( void ) {
		numOpenEdges = 0;
		const int numHalf = NumTris() * 3;
		const int numVerts = NumVerts();
		std::vector<int32_t> start( static_cast<size_t>( numVerts ) + 1, 0 );
		std::vector<int32_t> order( numHalf );
		for ( int pass = 0; pass < 2; pass++ ) {
			for ( int h = 0; h < numHalf; h++ ) {
				const OccluderTri_t &tri = tris[ h / 3 ];
				const int low = (std::min)( tri.verts[ h % 3 ], tri.verts[ ( h + 1 ) % 3 ] );
				if ( pass == 0 ) {
					start[ low + 1 ]++;
				} else {
					order[ start[ low ]++ ] = h;
				}
			}
			if ( pass == 0 ) {
				for ( int v = 0; v < numVerts; v++ ) {
					start[ v + 1 ] += start[ v ];
				}
			}
		}
		// Each start now names the end of its run.
		const auto other = [this]( int h ) {
			const OccluderTri_t &tri = tris[ h / 3 ];
			return (std::max)( tri.verts[ h % 3 ], tri.verts[ ( h + 1 ) % 3 ] );
		};
		int first = 0;
		for ( int v = 0; v < numVerts; v++ ) {
			const int last = start[ v ];
			std::sort( order.begin() + first, order.begin() + last, [&other]( int a, int b ) {
				const int oa = other( a );
				const int ob = other( b );
				return oa != ob ? oa < ob : a < b;
			} );
			for ( int i = first; i < last; ) {
				int end = i;
				int balance = 0;
				const int farVertex = other( order[ i ] );
				while ( end < last && other( order[ end ] ) == farVertex ) {
					const int h = order[ end ];
					balance += tris[ h / 3 ].verts[ h % 3 ] == v ? 1 : -1;
					end++;
				}
				for ( int j = i; j < end; j++ ) {
					const int next = j + 1 < end ? order[ j + 1 ] : order[ i ];
					tris[ order[ j ] / 3 ].twin[ order[ j ] % 3 ] = balance == 0 ? next : -1;
				}
				if ( balance != 0 ) {
					numOpenEdges++;
				}
				i = end;
			}
			first = last;
		}
	}

	struct buildTri_t {
		float	mins[ 3 ];
		float	maxs[ 3 ];
		int32_t	tri;
	};

	/*
	====================
	BuildTree

	A bounding volume tree over the triangles. Splits at the binned position with
	the smallest expected ray cost and leaves the triangles in leaf order, so a
	leaf reads them in place.
	====================
	*/
	void	BuildTree( void ) {
		nodes.clear();
		const int numTris = NumTris();
		if ( numTris == 0 ) {
			return;
		}
		std::vector<buildTri_t> build( numTris );
		for ( int t = 0; t < numTris; t++ ) {
			buildTri_t &bt = build[ t ];
			bt.tri = t;
			for ( int i = 0; i < 3; i++ ) {
				const float a = Position( tris[ t ].verts[ 0 ] )[ i ];
				const float b = Position( tris[ t ].verts[ 1 ] )[ i ];
				const float c = Position( tris[ t ].verts[ 2 ] )[ i ];
				bt.mins[ i ] = (std::min)( a, (std::min)( b, c ) );
				bt.maxs[ i ] = (std::max)( a, (std::max)( b, c ) );
			}
		}
		struct range_t { int32_t node, first, count, depth; };
		std::vector<range_t> work;
		nodes.reserve( static_cast<size_t>( numTris ) );
		nodes.push_back( OccluderNode_t() );
		work.push_back( { 0, 0, numTris, 0 } );
		while ( !work.empty() ) {
			const range_t r = work.back();
			work.pop_back();
			float mins[ 3 ] = { 1.0e30f, 1.0e30f, 1.0e30f }, maxs[ 3 ] = { -1.0e30f, -1.0e30f, -1.0e30f };
			float cmin[ 3 ] = { 1.0e30f, 1.0e30f, 1.0e30f }, cmax[ 3 ] = { -1.0e30f, -1.0e30f, -1.0e30f };
			for ( int i = r.first; i < r.first + r.count; i++ ) {
				for ( int k = 0; k < 3; k++ ) {
					mins[ k ] = (std::min)( mins[ k ], build[ i ].mins[ k ] );
					maxs[ k ] = (std::max)( maxs[ k ], build[ i ].maxs[ k ] );
					const float c = build[ i ].mins[ k ] + build[ i ].maxs[ k ];
					cmin[ k ] = (std::min)( cmin[ k ], c );
					cmax[ k ] = (std::max)( cmax[ k ], c );
				}
			}
			OccluderNode_t node;
			for ( int k = 0; k < 3; k++ ) {
				node.mins[ k ] = mins[ k ];
				node.maxs[ k ] = maxs[ k ];
			}
			node.first = r.first;
			node.count = r.count;
			int axis = 0;
			for ( int k = 1; k < 3; k++ ) {
				if ( cmax[ k ] - cmin[ k ] > cmax[ axis ] - cmin[ axis ] ) {
					axis = k;
				}
			}
			const float extent = cmax[ axis ] - cmin[ axis ];
			// The traversal stack holds one entry per level and one more.
			if ( r.count > OCC_BVH_LEAF_TRIS && r.depth < OCC_BVH_STACK - 2 ) {
				int split = r.count / 2;
				bool divided = false;
				if ( extent > 0.0f && r.depth < 40 ) {
					static constexpr int BINS = 12;
					struct bin_t { float mins[ 3 ], maxs[ 3 ]; int count; } bins[ BINS ];
					for ( int b = 0; b < BINS; b++ ) {
						for ( int k = 0; k < 3; k++ ) {
							bins[ b ].mins[ k ] = 1.0e30f;
							bins[ b ].maxs[ k ] = -1.0e30f;
						}
						bins[ b ].count = 0;
					}
					const float scale = static_cast<float>( BINS ) / extent;
					const float base = cmin[ axis ];
					const auto binOf = [axis, scale, base]( const buildTri_t &bt ) {
						const int b = static_cast<int>( ( bt.mins[ axis ] + bt.maxs[ axis ] - base ) * scale );
						return b < 0 ? 0 : ( b >= BINS ? BINS - 1 : b );
					};
					for ( int i = r.first; i < r.first + r.count; i++ ) {
						bin_t &bin = bins[ binOf( build[ i ] ) ];
						bin.count++;
						for ( int k = 0; k < 3; k++ ) {
							bin.mins[ k ] = (std::min)( bin.mins[ k ], build[ i ].mins[ k ] );
							bin.maxs[ k ] = (std::max)( bin.maxs[ k ], build[ i ].maxs[ k ] );
						}
					}
					const auto area = []( const bin_t &b ) {
						const float x = b.maxs[ 0 ] - b.mins[ 0 ];
						const float y = b.maxs[ 1 ] - b.mins[ 1 ];
						const float z = b.maxs[ 2 ] - b.mins[ 2 ];
						return b.count > 0 ? x * y + y * z + z * x : 0.0f;
					};
					const auto merge = []( bin_t &into, const bin_t &from ) {
						into.count += from.count;
						for ( int k = 0; k < 3; k++ ) {
							into.mins[ k ] = (std::min)( into.mins[ k ], from.mins[ k ] );
							into.maxs[ k ] = (std::max)( into.maxs[ k ], from.maxs[ k ] );
						}
					};
					bin_t right[ BINS ];
					right[ BINS - 1 ] = bins[ BINS - 1 ];
					for ( int b = BINS - 2; b > 0; b-- ) {
						right[ b ] = right[ b + 1 ];
						merge( right[ b ], bins[ b ] );
					}
					bin_t left = bins[ 0 ];
					float bestCost = 1.0e38f;
					int bestBin = 0;
					for ( int b = 1; b < BINS; b++ ) {
						if ( left.count > 0 && right[ b ].count > 0 ) {
							const float cost = area( left ) * left.count + area( right[ b ] ) * right[ b ].count;
							if ( cost < bestCost ) {
								bestCost = cost;
								bestBin = b;
							}
						}
						merge( left, bins[ b ] );
					}
					if ( bestBin > 0 ) {
						const auto mid = std::partition( build.begin() + r.first, build.begin() + r.first + r.count,
							[&binOf, bestBin]( const buildTri_t &bt ) { return binOf( bt ) < bestBin; } );
						split = static_cast<int>( mid - ( build.begin() + r.first ) );
						divided = split > 0 && split < r.count;
					}
				}
				if ( !divided ) {
					split = r.count / 2;
					std::nth_element( build.begin() + r.first, build.begin() + r.first + split,
						build.begin() + r.first + r.count, [axis]( const buildTri_t &a, const buildTri_t &b ) {
							const float ca = a.mins[ axis ] + a.maxs[ axis ];
							const float cb = b.mins[ axis ] + b.maxs[ axis ];
							return ca != cb ? ca < cb : a.tri < b.tri;
						} );
				}
				node.first = static_cast<int32_t>( nodes.size() );
				node.count = 0;
				nodes.push_back( OccluderNode_t() );
				nodes.push_back( OccluderNode_t() );
				work.push_back( { node.first, r.first, split, r.depth + 1 } );
				work.push_back( { node.first + 1, r.first + split, r.count - split, r.depth + 1 } );
			}
			nodes[ r.node ] = node;
		}

		// Put the triangles in leaf order and follow the move in their links.
		std::vector<int32_t> moved( numTris );
		for ( int t = 0; t < numTris; t++ ) {
			moved[ build[ t ].tri ] = t;
		}
		std::vector<OccluderTri_t> sorted( numTris );
		for ( int t = 0; t < numTris; t++ ) {
			OccluderTri_t &tri = sorted[ t ];
			tri = tris[ build[ t ].tri ];
			for ( int e = 0; e < 3; e++ ) {
				if ( tri.twin[ e ] >= 0 ) {
					tri.twin[ e ] = moved[ tri.twin[ e ] / 3 ] * 3 + tri.twin[ e ] % 3;
				}
			}
		}
		tris.swap( sorted );
	}
};

/*
===============================================================================

	Query cone

===============================================================================
*/

struct OcclusionView_t {
	float	eye[ 3 ];
	float	forward[ 3 ];
	float	nearDepth;			// nothing closer than this along forward is drawn
};

// An oriented box in world space; the axes are unit length.
struct OcclusionBox_t {
	float	center[ 3 ];
	float	axis[ 3 ][ 3 ];
	float	extents[ 3 ];
};

// The directions in which the eye could see a box through a window.
struct OcclusionCone_t {
	int		numCorners;
	float	corner[ OCC_MAX_CONE_CORNERS ][ 3 ];	// relative to the eye, any length
	float	plane[ 3 ][ OCC_CONE_PLANES ];			// inward normals; an unused one is zero
	double	reference[ 3 ];							// a direction inside
	float	minDepth;								// of the box along forward
};

enum occlusionConeResult_t {
	OCC_CONE_OK,
	OCC_CONE_ENCLOSING,		// the eye is inside the box, or too near to it
	OCC_CONE_EMPTY			// no direction to the box passes through the window
};

/*
====================
OffsetShift

A polygon offset moves a surface towards the eye by whole steps of the window
depth. That depth is a constant minus nearPlane / distance, so a point at the
distance d is drawn at d / ( 1 + d * shift ). A step is 2^-24 in a depth buffer
of 24 bits or of floats, and drivers may take twice that.
====================
*/
static inline float OffsetShift( float steps, float nearPlane ) {
	return steps * ( 1.0f / 8388608.0f ) / nearPlane;
}

/*
====================
PullBox

Scales a box about the eye, so that no point of it stays farther away than the
shift can draw it. Each point keeps its direction.
====================
*/
static inline void PullBox( const float *eye, float shift, OcclusionBox_t &box ) {
	const float to[ 3 ] = { box.center[ 0 ] - eye[ 0 ], box.center[ 1 ] - eye[ 1 ], box.center[ 2 ] - eye[ 2 ] };
	const float farthest = Length3( to ) + Length3( box.extents );
	const float scale = 1.0f / ( 1.0f + farthest * shift );
	for ( int i = 0; i < 3; i++ ) {
		box.center[ i ] = eye[ i ] + to[ i ] * scale;
		box.extents[ i ] *= scale;
	}
}

/*
====================
PadBox

Grows a box so that its outline moves out by far more than the raster grid can
move a vertex at any distance, and its nearest side by more than the depth
buffer can confuse.
====================
*/
static inline void PadBox( const float *eye, OcclusionBox_t &box ) {
	const float to[ 3 ] = { box.center[ 0 ] - eye[ 0 ], box.center[ 1 ] - eye[ 1 ], box.center[ 2 ] - eye[ 2 ] };
	const float farthest = Length3( to ) + Length3( box.extents );
	const float pad = 1.0f + farthest * 0.003f;
	for ( int i = 0; i < 3; i++ ) {
		box.extents[ i ] += pad;
	}
}

/*
====================
BuildCone

windowPlanes are the inward normals of four planes through the eye.
====================
*/
static inline occlusionConeResult_t BuildCone( const OcclusionView_t &view, const OcclusionBox_t &box,
		const float windowPlanes[ 4 ][ 3 ], OcclusionCone_t &cone ) {
	// The corners of each face, counter-clockwise from outside; bit k of a corner
	// is its side along axis k.
	static const uint8_t faces[ 6 ][ 4 ] = {
		{ 0, 4, 6, 2 }, { 1, 3, 7, 5 },
		{ 0, 1, 5, 4 }, { 2, 6, 7, 3 },
		{ 0, 2, 3, 1 }, { 4, 5, 7, 6 } };

	const float toEye[ 3 ] = { view.eye[ 0 ] - box.center[ 0 ], view.eye[ 1 ] - box.center[ 1 ], view.eye[ 2 ] - box.center[ 2 ] };
	float third[ 3 ];
	Cross3( box.axis[ 0 ], box.axis[ 1 ], third );
	const float handed = Dot3( third, box.axis[ 2 ] ) < 0.0f ? -1.0f : 1.0f;
	uint8_t out[ 8 ] = { 0, 0, 0, 0, 0, 0, 0, 0 };
	bool outside = false;
	for ( int k = 0; k < 3; k++ ) {
		const float e = Dot3( toEye, box.axis[ k ] );
		if ( fabsf( e ) <= box.extents[ k ] ) {
			continue;
		}
		outside = true;
		// An edge shared by two seen faces runs both ways and drops out, which
		// leaves the outline.
		const uint8_t *face = faces[ k * 2 + ( e > 0.0f ? 1 : 0 ) ];
		for ( int i = 0; i < 4; i++ ) {
			const int a = face[ i ];
			const int b = face[ ( i + 1 ) & 3 ];
			if ( out[ b ] & ( 1 << a ) ) {
				out[ b ] &= ~( 1 << a );
			} else {
				out[ a ] |= 1 << b;
			}
		}
	}
	if ( !outside ) {
		return OCC_CONE_ENCLOSING;
	}

	int vert = 0;
	while ( vert < 8 && out[ vert ] == 0 ) {
		vert++;
	}
	float corners[ 2 ][ OCC_MAX_CONE_CORNERS ][ 3 ];
	int num = 0;
	for ( const int begin = vert; num < 6 && vert < 8; ) {
		float *c = corners[ 0 ][ num++ ];
		for ( int i = 0; i < 3; i++ ) {
			c[ i ] = -toEye[ i ];
			for ( int k = 0; k < 3; k++ ) {
				c[ i ] += ( vert & ( 1 << k ) ) ? box.axis[ k ][ i ] * box.extents[ k ] : -box.axis[ k ][ i ] * box.extents[ k ];
			}
		}
		int next = 0;
		while ( next < 8 && !( out[ vert ] & ( 1 << next ) ) ) {
			next++;
		}
		vert = next;
		if ( vert == begin ) {
			break;
		}
	}
	if ( vert >= 8 || num < 4 ) {
		return OCC_CONE_ENCLOSING;
	}

	memset( cone.plane, 0, sizeof( cone.plane ) );
	int numPlanes = 0;
	for ( int i = 0; i < num; i++ ) {
		const float *a = corners[ 0 ][ i ];
		const float *b = corners[ 0 ][ ( i + 1 ) % num ];
		float n[ 3 ];
		Cross3( b, a, n );
		const float len = Length3( n );
		// An edge seen almost end on has no usable plane; without it the cone is
		// only larger.
		if ( len < 1.0e-3f * Length3( a ) * Length3( b ) ) {
			continue;
		}
		for ( int k = 0; k < 3; k++ ) {
			cone.plane[ k ][ numPlanes ] = n[ k ] * handed / len;
		}
		numPlanes++;
	}

	int from = 0;
	for ( int p = 0; p < 4; p++ ) {
		float side[ OCC_MAX_CONE_CORNERS ];
		bool anyOut = false, anyIn = false;
		for ( int i = 0; i < num; i++ ) {
			side[ i ] = Dot3( windowPlanes[ p ], corners[ from ][ i ] );
			anyOut |= side[ i ] < 0.0f;
			anyIn |= side[ i ] > 0.0f;
		}
		if ( !anyIn ) {
			return OCC_CONE_EMPTY;
		}
		for ( int k = 0; k < 3; k++ ) {
			cone.plane[ k ][ numPlanes ] = windowPlanes[ p ][ k ];
		}
		numPlanes++;
		if ( !anyOut ) {
			continue;
		}
		int clipped = 0;
		for ( int i = 0; i < num && clipped + 2 <= OCC_MAX_CONE_CORNERS; i++ ) {
			const int j = ( i + 1 ) % num;
			const float *a = corners[ from ][ i ];
			const float *b = corners[ from ][ j ];
			if ( side[ i ] >= 0.0f ) {
				memcpy( corners[ from ^ 1 ][ clipped++ ], a, sizeof( float ) * 3 );
			}
			if ( ( side[ i ] >= 0.0f ) != ( side[ j ] >= 0.0f ) ) {
				const float t = side[ i ] / ( side[ i ] - side[ j ] );
				float *c = corners[ from ^ 1 ][ clipped++ ];
				for ( int k = 0; k < 3; k++ ) {
					c[ k ] = a[ k ] + ( b[ k ] - a[ k ] ) * t;
				}
			}
		}
		from ^= 1;
		num = clipped;
		if ( num < 3 ) {
			return OCC_CONE_EMPTY;
		}
	}

	cone.numCorners = num;
	double ref[ 3 ] = { 0.0, 0.0, 0.0 };
	for ( int i = 0; i < num; i++ ) {
		const float *c = corners[ from ][ i ];
		memcpy( cone.corner[ i ], c, sizeof( float ) * 3 );
		const float len = Length3( c );
		if ( Dot3( c, view.forward ) <= len * 1.0e-3f ) {
			return OCC_CONE_ENCLOSING;
		}
		// Uneven weights keep the direction off the symmetries that map geometry
		// is full of, where it would run along an edge.
		const double w = ( 1.0 + 0.137 * ( i % 3 ) + 0.0713 * ( i & 1 ) ) / len;
		for ( int k = 0; k < 3; k++ ) {
			ref[ k ] += c[ k ] * w;
		}
	}
	const double refLen = sqrt( ref[ 0 ] * ref[ 0 ] + ref[ 1 ] * ref[ 1 ] + ref[ 2 ] * ref[ 2 ] );
	if ( refLen <= 1.0e-3 ) {
		return OCC_CONE_ENCLOSING;
	}
	for ( int k = 0; k < 3; k++ ) {
		cone.reference[ k ] = ref[ k ] / refLen;
	}
	cone.minDepth = -Dot3( view.forward, toEye );
	for ( int k = 0; k < 3; k++ ) {
		cone.minDepth -= fabsf( Dot3( view.forward, box.axis[ k ] ) ) * box.extents[ k ];
	}
	return OCC_CONE_OK;
}

// One bit per plane that has the point (relative to the eye) on its outer side.
static inline int ConeOutcodeScalar( const OcclusionCone_t &cone, const float *p ) {
	int code = 0;
	for ( int i = 0; i < OCC_CONE_PLANES; i++ ) {
		const float x = cone.plane[ 0 ][ i ] * p[ 0 ];
		const float y = cone.plane[ 1 ][ i ] * p[ 1 ];
		const float z = cone.plane[ 2 ][ i ] * p[ 2 ];
		code |= ( x + y ) + z < 0.0f ? 1 << i : 0;
	}
	return code;
}

static inline int ConeOutcode( const OcclusionCone_t &cone, const float *p ) {
#if defined( OPENQ4_OCCLUSION_SSE2 )
	const __m128 x = _mm_set1_ps( p[ 0 ] );
	const __m128 y = _mm_set1_ps( p[ 1 ] );
	const __m128 z = _mm_set1_ps( p[ 2 ] );
	const __m128 zero = _mm_setzero_ps();
	int code = 0;
	for ( int i = 0; i < OCC_CONE_PLANES; i += 4 ) {
		const __m128 d = _mm_add_ps( _mm_add_ps(
			_mm_mul_ps( _mm_loadu_ps( &cone.plane[ 0 ][ i ] ), x ),
			_mm_mul_ps( _mm_loadu_ps( &cone.plane[ 1 ][ i ] ), y ) ),
			_mm_mul_ps( _mm_loadu_ps( &cone.plane[ 2 ][ i ] ), z ) );
		code |= _mm_movemask_ps( _mm_cmplt_ps( d, zero ) ) << i;
	}
	return code;
#elif defined( OPENQ4_OCCLUSION_NEON )
	static const uint32_t bits[ 4 ] = { 1, 2, 4, 8 };
	const uint32x4_t bit = vld1q_u32( bits );
	int code = 0;
	for ( int i = 0; i < OCC_CONE_PLANES; i += 4 ) {
		const float32x4_t d = vaddq_f32( vaddq_f32(
			vmulq_n_f32( vld1q_f32( &cone.plane[ 0 ][ i ] ), p[ 0 ] ),
			vmulq_n_f32( vld1q_f32( &cone.plane[ 1 ][ i ] ), p[ 1 ] ) ),
			vmulq_n_f32( vld1q_f32( &cone.plane[ 2 ][ i ] ), p[ 2 ] ) );
		const uint32x4_t under = vandq_u32( vcltq_f32( d, vdupq_n_f32( 0.0f ) ), bit );
		const uint32x2_t pair = vorr_u32( vget_low_u32( under ), vget_high_u32( under ) );
		code |= static_cast<int>( vget_lane_u32( pair, 0 ) | vget_lane_u32( pair, 1 ) ) << i;
	}
	return code;
#else
	return ConeOutcodeScalar( cone, p );
#endif
}

/*
===============================================================================

	Flood

===============================================================================
*/

enum occlusionFloodResult_t {
	OCC_FLOOD_HIDDEN,
	OCC_FLOOD_MISSED,		// the seed does not reach the cone, or covers none of it
	OCC_FLOOD_OPEN,			// an unpaired edge crosses the cone
	OCC_FLOOD_NOT_IN_FRONT,	// a triangle in the cone is not in front of the box
	OCC_FLOOD_NOT_DRAWN,	// a triangle in the cone is not drawn in this view
	OCC_FLOOD_TOO_LARGE,
	OCC_FLOOD_FAILED_BEFORE	// joins triangles that an earlier flood of the query failed on
};

// Working storage, reused between queries of one thread.
class OcclusionScratch_t {
public:
	void	Begin( int numTris ) {
		if ( static_cast<int>( stamps.size() ) != numTris ) {
			stamps.assign( static_cast<size_t>( numTris ), 0u );
			current = 0;
		}
		if ( current > 0xFFFFFF00u ) {
			std::fill( stamps.begin(), stamps.end(), 0u );
			current = 0;
		}
		queryStart = current + 1;
	}

	// Reached by a flood of this query.
	bool	Seen( int tri ) const { return stamps[ tri ] >= queryStart; }

	struct entry_t {
		int32_t	tri;
		int32_t	code[ 3 ];
		float	rel[ 3 ][ 3 ];
	};

	entry_t					entries[ OCC_MAX_FLOOD_TRIS ];
	std::vector<uint32_t>	stamps;
	uint32_t				current = 0;		// stamp of the running flood
	uint32_t				queryStart = 1;		// stamp of the query's first flood
	int						trisVisited = 0;
};

// Whether the arc from a to b may cross the cone. The outcodes already let it by.
static inline bool EdgeMayCrossCone( const OcclusionCone_t &cone, const float *a, const float *b ) {
	float n[ 3 ];
	Cross3( a, b, n );
	const float margin = 1.0e-5f * Length3( a ) * Length3( b );
	int above = 0, below = 0;
	for ( int i = 0; i < cone.numCorners; i++ ) {
		const float d = Dot3( n, cone.corner[ i ] );
		const float m = margin * Length3( cone.corner[ i ] );
		above += d > m ? 1 : 0;
		below += d < -m ? 1 : 0;
	}
	return above != cone.numCorners && below != cone.numCorners;
}

/*
====================
TriangleInFront

True when every point of the triangle inside the cone is drawn and nearer than
the box. eyeDist is the plane's distance along its normal, measured from the eye.
====================
*/
static inline bool TriangleInFront( const OcclusionView_t &view, const OcclusionBox_t &box, const OcclusionCone_t &cone,
		const OccluderTri_t &tri, const float rel[ 3 ][ 3 ], float eyeDist, bool planeUsable ) {
	const float z[ 3 ] = { Dot3( rel[ 0 ], view.forward ), Dot3( rel[ 1 ], view.forward ), Dot3( rel[ 2 ], view.forward ) };
	bool pastNear = (std::min)( z[ 0 ], (std::min)( z[ 1 ], z[ 2 ] ) ) >= view.nearDepth;
	bool nearer = (std::max)( z[ 0 ], (std::max)( z[ 1 ], z[ 2 ] ) ) <= cone.minDepth;
	if ( planeUsable && !nearer ) {
		float reach = 0.0f;
		for ( int i = 0; i < 3; i++ ) {
			reach += ( box.center[ i ] - view.eye[ i ] ) * tri.normal[ i ];
		}
		for ( int k = 0; k < 3; k++ ) {
			reach += fabsf( Dot3( tri.normal, box.axis[ k ] ) ) * box.extents[ k ];
		}
		nearer = reach <= eyeDist;
	}
	if ( nearer && pastNear ) {
		return true;
	}
	if ( !planeUsable ) {
		return false;
	}
	// The depth of a plane over the cone is greatest and least at its corners.
	float least = 1.0e30f, greatest = 0.0f;
	for ( int i = 0; i < cone.numCorners; i++ ) {
		const float down = Dot3( tri.normal, cone.corner[ i ] );
		if ( down >= -1.0e-4f * Length3( cone.corner[ i ] ) ) {
			return false;
		}
		const float depth = eyeDist / down * Dot3( view.forward, cone.corner[ i ] );
		least = (std::min)( least, depth );
		greatest = (std::max)( greatest, depth );
	}
	pastNear |= least >= view.nearDepth;
	nearer |= greatest <= cone.minDepth;
	return nearer && pastNear;
}

// Pixels from one corner to the other, both included.
struct OcclusionPixels_t {
	int		x1, y1, x2, y2;
};

/*
====================
TriangleDrawnWithin

A scissor rectangle can end short of the geometry it is made for. True when no
pixel of the wanted ones that the triangle may touch lies outside the drawn
ones. rows are x, y and w of the view projection for directions from the eye.
====================
*/
static inline bool TriangleDrawnWithin( const float rows[ 3 ][ 3 ], float width, float height, const float rel[ 3 ][ 3 ],
		const OcclusionPixels_t &wanted, const OcclusionPixels_t &drawn ) {
	const auto within = [&wanted, &drawn]( float x1, float y1, float x2, float y2 ) {
		// what the raster grid and rounding can move an edge by
		static constexpr float SLACK = 0.125f;
		const float left = (std::max)( floorf( x1 - SLACK ), static_cast<float>( wanted.x1 ) );
		const float right = (std::min)( floorf( x2 + SLACK ), static_cast<float>( wanted.x2 ) );
		const float low = (std::max)( floorf( y1 - SLACK ), static_cast<float>( wanted.y1 ) );
		const float high = (std::min)( floorf( y2 + SLACK ), static_cast<float>( wanted.y2 ) );
		return left > right || low > high
			|| ( left >= static_cast<float>( drawn.x1 ) && right <= static_cast<float>( drawn.x2 )
				&& low >= static_cast<float>( drawn.y1 ) && high <= static_cast<float>( drawn.y2 ) );
	};
	float mins[ 2 ] = { 1.0e30f, 1.0e30f };
	float maxs[ 2 ] = { -1.0e30f, -1.0e30f };
	for ( int i = 0; i < 3; i++ ) {
		const float w = Dot3( rows[ 2 ], rel[ i ] );
		if ( !( w > 1.0f ) ) {
			// it reaches past the eye, so it can touch any pixel
			return within( -1.0e6f, -1.0e6f, 1.0e6f, 1.0e6f );
		}
		const float at[ 2 ] = { ( Dot3( rows[ 0 ], rel[ i ] ) / w + 1.0f ) * 0.5f * width, ( Dot3( rows[ 1 ], rel[ i ] ) / w + 1.0f ) * 0.5f * height };
		for ( int k = 0; k < 2; k++ ) {
			mins[ k ] = (std::min)( mins[ k ], at[ k ] );
			maxs[ k ] = (std::max)( maxs[ k ], at[ k ] );
		}
	}
	return within( mins[ 0 ], mins[ 1 ], maxs[ 0 ], maxs[ 1 ] );
}

/*
====================
FloodHides

Tries to prove from one triangle that the mesh hides the box. isDrawn( surface,
rel ) tells whether a triangle of a surface, given relative to the eye, is drawn
wherever the cone meets it.
====================
*/
template<class drawnFn_t>
static inline occlusionFloodResult_t FloodHides( const OccluderMesh_t &mesh, const OcclusionView_t &view, const OcclusionBox_t &box,
		const OcclusionCone_t &cone, int seed, const drawnFn_t &isDrawn, OcclusionScratch_t &scratch ) {
	typedef OcclusionScratch_t::entry_t entry_t;

	entry_t &first = scratch.entries[ 0 ];
	first.tri = seed;
	for ( int i = 0; i < 3; i++ ) {
		const float *p = mesh.Position( mesh.Tri( seed ).verts[ i ] );
		for ( int k = 0; k < 3; k++ ) {
			first.rel[ i ][ k ] = p[ k ] - view.eye[ k ];
		}
		first.code[ i ] = ConeOutcode( cone, first.rel[ i ] );
	}
	if ( first.code[ 0 ] & first.code[ 1 ] & first.code[ 2 ] ) {
		return OCC_FLOOD_MISSED;
	}
	scratch.stamps[ seed ] = ++scratch.current;

	int sheets = 0;
	int num = 1;
	for ( int done = 0; done < num; done++ ) {
		const entry_t &e = scratch.entries[ done ];
		const OccluderTri_t &tri = mesh.Tri( e.tri );
		scratch.trisVisited++;

		const bool hasArea = Dot3( tri.normal, tri.normal ) > 0.5f;
		const float eyeDist = tri.dist - Dot3( tri.normal, view.eye );
		const float size = (std::max)( Length3( e.rel[ 0 ] ), (std::max)( Length3( e.rel[ 1 ] ), Length3( e.rel[ 2 ] ) ) );
		// Seen this nearly edge on, rounding to the raster grid may turn the
		// triangle round, so it is held to the rules for both sides.
		const bool edgeOn = !hasArea || fabsf( eyeDist ) < size * 0.004f;
		const bool front = hasArea && eyeDist < 0.0f;
		if ( front || edgeOn ) {
			if ( !isDrawn( tri.surface, e.rel ) ) {
				return OCC_FLOOD_NOT_DRAWN;
			}
			if ( !TriangleInFront( view, box, cone, tri, e.rel, eyeDist, front ) ) {
				return OCC_FLOOD_NOT_IN_FRONT;
			}
		}

		// Count the sheet when the reference direction passes through it. The
		// differences are exact in double, so both sides of an edge agree.
		{
			double p[ 3 ][ 3 ];
			for ( int i = 0; i < 3; i++ ) {
				const float *v = mesh.Position( tri.verts[ i ] );
				for ( int k = 0; k < 3; k++ ) {
					p[ i ][ k ] = static_cast<double>( v[ k ] ) - static_cast<double>( view.eye[ k ] );
				}
			}
			int positive = 0, negative = 0;
			for ( int i = 0; i < 3; i++ ) {
				const double *a = p[ i ];
				const double *b = p[ ( i + 1 ) % 3 ];
				const double side = cone.reference[ 0 ] * ( a[ 1 ] * b[ 2 ] - a[ 2 ] * b[ 1 ] )
					+ cone.reference[ 1 ] * ( a[ 2 ] * b[ 0 ] - a[ 0 ] * b[ 2 ] )
					+ cone.reference[ 2 ] * ( a[ 0 ] * b[ 1 ] - a[ 1 ] * b[ 0 ] );
				const double doubt = 1.0e-9 * static_cast<double>( size ) * static_cast<double>( size );
				positive += side > doubt ? 1 : 0;
				negative += side < -doubt ? 1 : 0;
			}
			if ( positive + negative < 3 ) {
				if ( positive == 0 || negative == 0 ) {
					return OCC_FLOOD_MISSED;
				}
			} else if ( negative == 3 ) {
				// Counter-clockwise from the eye gives negative triple products. The
				// same signs come from a triangle behind the eye with the other side
				// towards it, whose directions point away from the reference.
				const double det = p[ 0 ][ 0 ] * ( p[ 1 ][ 1 ] * p[ 2 ][ 2 ] - p[ 1 ][ 2 ] * p[ 2 ][ 1 ] )
					+ p[ 0 ][ 1 ] * ( p[ 1 ][ 2 ] * p[ 2 ][ 0 ] - p[ 1 ][ 0 ] * p[ 2 ][ 2 ] )
					+ p[ 0 ][ 2 ] * ( p[ 1 ][ 0 ] * p[ 2 ][ 1 ] - p[ 1 ][ 1 ] * p[ 2 ][ 0 ] );
				sheets += det < 0.0 ? 1 : 0;
			} else if ( positive == 3 ) {
				const double det = p[ 0 ][ 0 ] * ( p[ 1 ][ 1 ] * p[ 2 ][ 2 ] - p[ 1 ][ 2 ] * p[ 2 ][ 1 ] )
					+ p[ 0 ][ 1 ] * ( p[ 1 ][ 2 ] * p[ 2 ][ 0 ] - p[ 1 ][ 0 ] * p[ 2 ][ 2 ] )
					+ p[ 0 ][ 2 ] * ( p[ 1 ][ 0 ] * p[ 2 ][ 1 ] - p[ 1 ][ 1 ] * p[ 2 ][ 0 ] );
				sheets -= det > 0.0 ? 1 : 0;
			}
		}

		for ( int i = 0; i < 3; i++ ) {
			const int j = ( i + 1 ) % 3;
			if ( e.code[ i ] & e.code[ j ] ) {
				continue;
			}
			if ( tri.twin[ i ] < 0 ) {
				if ( EdgeMayCrossCone( cone, e.rel[ i ], e.rel[ j ] ) ) {
					return OCC_FLOOD_OPEN;
				}
				continue;
			}
			for ( int h = tri.twin[ i ]; h != e.tri * 3 + i; h = mesh.Tri( h / 3 ).twin[ h % 3 ] ) {
				const int t = h / 3;
				if ( scratch.Seen( t ) ) {
					if ( scratch.stamps[ t ] == scratch.current ) {
						continue;
					}
					return OCC_FLOOD_FAILED_BEFORE;
				}
				if ( num == OCC_MAX_FLOOD_TRIS ) {
					return OCC_FLOOD_TOO_LARGE;
				}
				scratch.stamps[ t ] = scratch.current;
				const OccluderTri_t &other = mesh.Tri( t );
				entry_t &o = scratch.entries[ num++ ];
				o.tri = t;
				for ( int k = 0; k < 3; k++ ) {
					if ( other.verts[ k ] == tri.verts[ i ] ) {
						memcpy( o.rel[ k ], e.rel[ i ], sizeof( o.rel[ k ] ) );
						o.code[ k ] = e.code[ i ];
					} else if ( other.verts[ k ] == tri.verts[ j ] ) {
						memcpy( o.rel[ k ], e.rel[ j ], sizeof( o.rel[ k ] ) );
						o.code[ k ] = e.code[ j ];
					} else {
						const float *p = mesh.Position( other.verts[ k ] );
						for ( int c = 0; c < 3; c++ ) {
							o.rel[ k ][ c ] = p[ c ] - view.eye[ c ];
						}
						o.code[ k ] = ConeOutcode( cone, o.rel[ k ] );
					}
				}
			}
		}
	}
	return sheets > 0 ? OCC_FLOOD_HIDDEN : OCC_FLOOD_MISSED;
}

/*
====================
BoxHidden

True when the mesh hides the box in every direction of the window. seed is the
triangle that proved it last time, or -1, and is updated. Looking for another
costs a ray through the world and is done only when search allows it; searched
tells whether it was.
====================
*/
template<class drawnFn_t>
static inline bool BoxHidden( const OccluderMesh_t &mesh, const OcclusionView_t &view, const OcclusionBox_t &box,
		const OcclusionCone_t &cone, int &seed, bool search, const drawnFn_t &isDrawn,
		OcclusionScratch_t &scratch, bool &searched ) {
	scratch.Begin( mesh.NumTris() );
	searched = false;
	if ( seed >= 0 && seed < mesh.NumTris() ) {
		if ( FloodHides( mesh, view, box, cone, seed, isDrawn, scratch ) == OCC_FLOOD_HIDDEN ) {
			return true;
		}
	}
	searched = search;
	if ( !search ) {
		return false;
	}
	const float dir[ 3 ] = { static_cast<float>( cone.reference[ 0 ] ), static_cast<float>( cone.reference[ 1 ] ),
		static_cast<float>( cone.reference[ 2 ] ) };
	const float to[ 3 ] = { box.center[ 0 ] - view.eye[ 0 ], box.center[ 1 ] - view.eye[ 1 ], box.center[ 2 ] - view.eye[ 2 ] };
	int hits[ OCC_MAX_RAY_HITS ];
	const int numHits = mesh.RayHits( view.eye, dir, Length3( to ), hits );
	for ( int i = 0; i < numHits; i++ ) {
		if ( scratch.Seen( hits[ i ] ) ) {
			continue;
		}
		if ( FloodHides( mesh, view, box, cone, hits[ i ], isDrawn, scratch ) == OCC_FLOOD_HIDDEN ) {
			seed = hits[ i ];
			return true;
		}
	}
	return false;
}

/*
===============================================================================

	When to ask

===============================================================================
*/

static constexpr uint32_t OCC_MAX_RETEST_FRAMES = 16;

// What is remembered about one object between frames. Forgetting it, or mixing
// up two objects, costs time and never hides anything.
struct OcclusionItem_t {
	int32_t		seed = -1;			// triangle that hid it last
	uint32_t	nextFrame = 0;
	uint8_t		interval = 0;
	bool		hidden = false;
};

// A hidden object has to be proved hidden again in every frame. One that was
// seen is most likely seen again, so it waits longer after every failure.
static inline bool ItemIsDue( const OcclusionItem_t &item, uint32_t frame ) {
	return item.hidden || static_cast<int32_t>( frame - item.nextFrame ) >= 0;
}

// salt spreads objects that failed together over the following frames.
static inline void ItemTested( OcclusionItem_t &item, uint32_t frame, uint32_t salt, bool hidden ) {
	item.hidden = hidden;
	if ( hidden ) {
		item.interval = 0;
		return;
	}
	const uint32_t interval = item.interval == 0 ? 1u : std::min<uint32_t>( item.interval * 2u, OCC_MAX_RETEST_FRAMES );
	item.interval = static_cast<uint8_t>( interval );
	item.nextFrame = frame + interval + ( interval > 1 ? salt % ( interval / 2 + 1 ) : 0u );
}

/*
====================
OcclusionGovernor_t

Turns the software stage off where it costs more than it saves. It reads only
the numbers it is given, so one history always leads to the same decisions, and
since a culled object is an unseen one, no decision changes the picture.

It judges whole windows of frames. Running goes on while the saving covers the
cost; starting again asks for a clear profit, and each rest without one lasts
twice as long as the one before.
====================
*/
class OcclusionGovernor_t {
public:
	enum state_t { TRYING, RUNNING, RESTING };

	static constexpr int	SETTLE_FRAMES = 16;		// not judged: every object is due after a rest
	static constexpr int	WINDOW_FRAMES = 32;
	static constexpr int	FIRST_REST = 256;
	static constexpr int	LONGEST_REST = 2048;
	static constexpr float	START_PROFIT = 1.5f;

	void	Reset( void ) { *this = OcclusionGovernor_t(); }

	state_t	State( void ) const { return state; }
	bool	ShouldRun( void ) const { return state != RESTING; }
	float	LastCost( void ) const { return lastCost; }
	float	LastSaving( void ) const { return lastSaving; }

	// Called once per frame, after the stage ran or was left out.
	void	Frame( float cost, float saving ) {
		frames++;
		if ( state == RESTING ) {
			if ( frames >= rest ) {
				Enter( TRYING );
			}
			return;
		}
		if ( state == TRYING && frames <= SETTLE_FRAMES ) {
			return;
		}
		costSum += cost;
		savingSum += saving;
		if ( ++counted < WINDOW_FRAMES ) {
			return;
		}
		lastCost = costSum / static_cast<float>( counted );
		lastSaving = savingSum / static_cast<float>( counted );
		const bool worthIt = savingSum >= costSum * ( state == TRYING ? START_PROFIT : 1.0f ) && savingSum > 0.0f;
		if ( worthIt ) {
			rest = FIRST_REST / 2;
			Enter( RUNNING );
		} else {
			rest = (std::min)( rest * 2, static_cast<int>( LONGEST_REST ) );
			Enter( RESTING );
		}
	}

private:
	state_t	state = TRYING;
	int		frames = 0;
	int		counted = 0;
	int		rest = FIRST_REST / 2;
	float	costSum = 0.0f;
	float	savingSum = 0.0f;
	float	lastCost = 0.0f;
	float	lastSaving = 0.0f;

	void	Enter( state_t next ) {
		state = next;
		frames = 0;
		counted = 0;
		costSum = 0.0f;
		savingSum = 0.0f;
	}
};

} // namespace occlusion
} // namespace openq4

#endif /* !__OCCLUSION_CULLING_CORE_H__ */
