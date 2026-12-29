// Native test for the renderer's parallel front-end geometry stages (REN-31):
//   1. Cost-balanced batching of ordered items (src/framework/ParallelBatchPlan.h).
//   2. The light-triangle and shadow-volume kernels (src/renderer/InteractionPrepCore.h)
//      against a plain per-triangle reference.
//   3. A view's light interactions prepared on idJobSystem workers into per-worker
//      frame slabs and committed in order, frame after frame, against one thread.
//   4. Vertex streams laid out in one reserved block (src/renderer/FrameStreamLayout.h),
//      written by the workers that make the vertices and handed over in order.
// With --bench it prints what waking workers costs on this machine and what the
// kernels cost per index.

#include "src/framework/ParallelBatchPlan.h"
#include "src/framework/ParallelJobSystem.h"
#include "src/renderer/FrameMemoryArena.h"
#include "src/renderer/FrameStreamLayout.h"
#include "src/renderer/InteractionPrepCore.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

#define TEST_REQUIRE( cond ) \
	do { \
		if ( !( cond ) ) { \
			std::fprintf( stderr, "TEST_REQUIRE FAILED (%s:%d): %s\n", __FILE__, __LINE__, #cond ); \
			std::exit( 1 ); \
		} \
	} while ( 0 )

namespace {

class Random {
public:
	explicit Random( std::uint32_t seed ) : state( seed * 2654435761u + 1u ) {}
	std::uint32_t Next() {
		state ^= state << 13;
		state ^= state >> 17;
		state ^= state << 5;
		return state;
	}
	int Below( int limit ) { return static_cast<int>( Next() % static_cast<std::uint32_t>( limit ) ); }
	float Signed() { return static_cast<float>( Below( 20001 ) - 10000 ) * 0.01f; }
private:
	std::uint32_t state;
};

// -------------------------------------------------------------------------
// batching

void CheckPlan( const std::vector<int> &costs, long long minBatch, int maxBatches ) {
	std::vector<openq4::parallelBatch_t> batches( static_cast<size_t>( maxBatches > 0 ? maxBatches : 1 ) + 1 );
	batches.back().first = -77;
	const int numItems = static_cast<int>( costs.size() );
	const int count = openq4::ParallelBatch_Plan( numItems, [&]( int i ) { return costs[static_cast<size_t>( i )]; },
		minBatch, maxBatches, batches.data() );
	TEST_REQUIRE( batches.back().first == -77 );
	if ( numItems == 0 || maxBatches <= 0 ) {
		TEST_REQUIRE( count == 0 );
		return;
	}
	TEST_REQUIRE( count >= 1 && count <= maxBatches );
	int next = 0;
	for ( int b = 0; b < count; ++b ) {
		TEST_REQUIRE( batches[static_cast<size_t>( b )].first == next );
		TEST_REQUIRE( batches[static_cast<size_t>( b )].count > 0 );
		long long cost = 0;
		for ( int i = 0; i < batches[static_cast<size_t>( b )].count; ++i ) {
			const int c = costs[static_cast<size_t>( next + i )];
			cost += c > 0 ? c : 1;
		}
		TEST_REQUIRE( count == 1 || cost >= minBatch );
		next += batches[static_cast<size_t>( b )].count;
	}
	TEST_REQUIRE( next == numItems );
}

void TestBatchPlan() {
	Random random( 7 );
	CheckPlan( {}, 100, 8 );
	CheckPlan( { 5 }, 100, 8 );
	CheckPlan( { 5, 5, 5 }, 100, 0 );
	CheckPlan( { 0, 0, 0, 0 }, 1, 2 );
	CheckPlan( { 1000000, 1, 1, 1, 1000000 }, 100, 4 );
	for ( int round = 0; round < 4000; ++round ) {
		std::vector<int> costs( static_cast<size_t>( random.Below( 200 ) ) );
		const int shape = random.Below( 3 );
		for ( int &cost : costs ) {
			cost = shape == 0 ? random.Below( 50 ) : ( shape == 1 ? 300 : ( random.Below( 20 ) == 0 ? 50000 : random.Below( 400 ) ) );
		}
		CheckPlan( costs, 1 + random.Below( 5000 ), 1 + random.Below( 40 ) );
	}

	// Equal items fill every batch evenly.
	openq4::parallelBatch_t batches[16];
	TEST_REQUIRE( openq4::ParallelBatch_Plan( 160, []( int ) { return 10; }, 1, 16, batches ) == 16 );
	for ( const openq4::parallelBatch_t &batch : batches ) {
		TEST_REQUIRE( batch.count == 10 );
	}
	// Work that is worth one batch is one batch.
	TEST_REQUIRE( openq4::ParallelBatch_Plan( 160, []( int ) { return 10; }, 1600, 16, batches ) == 1 );
	TEST_REQUIRE( openq4::ParallelBatch_MaxForWorkers( 6, 96 ) == 21 );
	TEST_REQUIRE( openq4::ParallelBatch_MaxForWorkers( 60, 96 ) == 96 );
}

// -------------------------------------------------------------------------
// kernels

struct Edge {
	int p1, p2;
	int v1, v2;
};

struct Surface {
	std::vector<float> verts;		// xyz
	std::vector<int> indexes;
	std::vector<Edge> edges;
	std::vector<float> planes;		// abcd for every face

	int NumVerts() const { return static_cast<int>( verts.size() / 3 ); }
	int NumIndexes() const { return static_cast<int>( indexes.size() ); }
	int NumFaces() const { return NumIndexes() / 3; }
};

// A wavy grid with every edge between two faces and dangling edges at the rim.
Surface MakeSurface( Random &random, int width, int height ) {
	Surface surface;
	for ( int y = 0; y <= height; ++y ) {
		for ( int x = 0; x <= width; ++x ) {
			surface.verts.push_back( static_cast<float>( x ) * 4.0f + random.Signed() * 0.01f );
			surface.verts.push_back( static_cast<float>( y ) * 4.0f + random.Signed() * 0.01f );
			surface.verts.push_back( random.Signed() * 0.1f );
		}
	}
	const int row = width + 1;
	for ( int y = 0; y < height; ++y ) {
		for ( int x = 0; x < width; ++x ) {
			const int a = y * row + x;
			const int quad[6] = { a, a + 1, a + row, a + 1, a + row + 1, a + row };
			surface.indexes.insert( surface.indexes.end(), quad, quad + 6 );
		}
	}
	const int faces = surface.NumFaces();
	for ( int f = 0; f < faces; ++f ) {
		for ( int side = 0; side < 3; ++side ) {
			const int v1 = surface.indexes[static_cast<size_t>( f * 3 + side )];
			const int v2 = surface.indexes[static_cast<size_t>( f * 3 + ( side + 1 ) % 3 )];
			bool found = false;
			for ( Edge &edge : surface.edges ) {
				if ( edge.v1 == v2 && edge.v2 == v1 && edge.p2 == faces ) {
					edge.p2 = f;
					found = true;
					break;
				}
			}
			if ( !found ) {
				surface.edges.push_back( { f, faces, v1, v2 } );
			}
		}
	}
	for ( int f = 0; f < faces; ++f ) {
		const float *v[3];
		for ( int side = 0; side < 3; ++side ) {
			v[side] = &surface.verts[static_cast<size_t>( surface.indexes[static_cast<size_t>( f * 3 + side )] * 3 )];
		}
		float d1[3], d2[3];
		for ( int k = 0; k < 3; ++k ) {
			d1[k] = v[1][k] - v[0][k];
			d2[k] = v[2][k] - v[0][k];
		}
		const float n[3] = { d1[1] * d2[2] - d1[2] * d2[1], d1[2] * d2[0] - d1[0] * d2[2], d1[0] * d2[1] - d1[1] * d2[0] };
		surface.planes.push_back( n[0] );
		surface.planes.push_back( n[1] );
		surface.planes.push_back( n[2] );
		surface.planes.push_back( -( n[0] * v[0][0] + n[1] * v[0][1] + n[2] * v[0][2] ) );
	}
	return surface;
}

struct Light {
	float origin[3];
	float lo[3], hi[3];		// the box it reaches
};

Light MakeLight( Random &random, const Surface &surface ) {
	Light light;
	const float *centre = &surface.verts[static_cast<size_t>( random.Below( surface.NumVerts() ) * 3 )];
	for ( int k = 0; k < 3; ++k ) {
		light.origin[k] = centre[k] + random.Signed() * 0.3f;
		const float radius = 4.0f + static_cast<float>( random.Below( 60 ) );
		light.lo[k] = light.origin[k] - radius;
		light.hi[k] = light.origin[k] + radius;
	}
	return light;
}

void CalcFacing( const Surface &surface, const Light &light, unsigned char *facing ) {
	const int faces = surface.NumFaces();
	for ( int f = 0; f < faces; ++f ) {
		const float *p = &surface.planes[static_cast<size_t>( f * 4 )];
		facing[f] = ( p[0] * light.origin[0] + p[1] * light.origin[1] + p[2] * light.origin[2] + p[3] ) >= 0.0f ? 1 : 0;
	}
	facing[faces] = 1;
}

void CalcCullBits( const Surface &surface, const Light &light, unsigned char *cullBits ) {
	for ( int v = 0; v < surface.NumVerts(); ++v ) {
		const float *xyz = &surface.verts[static_cast<size_t>( v * 3 )];
		unsigned char bits = 0;
		for ( int k = 0; k < 3; ++k ) {
			bits = static_cast<unsigned char>( bits | ( xyz[k] < light.lo[k] ? 1 << k : 0 ) | ( xyz[k] > light.hi[k] ? 8 << k : 0 ) );
		}
		cullBits[v] = bits;
	}
}

std::vector<int> ReferenceSelect( const Surface &surface, const unsigned char *facing, const unsigned char *cullBits ) {
	std::vector<int> result;
	for ( int f = 0; f < surface.NumFaces(); ++f ) {
		if ( facing != nullptr && !facing[f] ) {
			continue;
		}
		const int *tri = &surface.indexes[static_cast<size_t>( f * 3 )];
		if ( cullBits != nullptr && ( cullBits[tri[0]] & cullBits[tri[1]] & cullBits[tri[2]] ) ) {
			continue;
		}
		result.insert( result.end(), tri, tri + 3 );
	}
	return result;
}

struct Volume {
	int faces;
	int sideIndexes;
	std::vector<int> indexes;
};

Volume ReferenceVolume( const Surface &surface, std::vector<unsigned char> facing, const unsigned char *cullBits ) {
	Volume volume;
	volume.faces = 0;
	volume.sideIndexes = 0;
	for ( int f = 0; f < surface.NumFaces(); ++f ) {
		const int *tri = &surface.indexes[static_cast<size_t>( f * 3 )];
		if ( facing[static_cast<size_t>( f )] ) {
			continue;
		}
		if ( cullBits != nullptr && ( cullBits[tri[0]] & cullBits[tri[1]] & cullBits[tri[2]] ) ) {
			facing[static_cast<size_t>( f )] = 1;
		} else {
			volume.faces++;
		}
	}
	if ( volume.faces == 0 ) {
		return volume;
	}
	for ( const Edge &edge : surface.edges ) {
		const bool lit1 = facing[static_cast<size_t>( edge.p1 )] != 0;
		const bool lit2 = facing[static_cast<size_t>( edge.p2 )] != 0;
		if ( lit1 == lit2 ) {
			continue;
		}
		const int near1 = edge.v1 * 2, far1 = near1 + 1;
		const int near2 = edge.v2 * 2, far2 = near2 + 1;
		// one quad between the edge and its projection, wound away from the lit face
		const int wall[6] = {
			near1, lit1 ? far2 : near2, lit1 ? near2 : far2,
			lit1 ? near1 : far1, lit1 ? far1 : near1, far2
		};
		volume.indexes.insert( volume.indexes.end(), wall, wall + 6 );
	}
	volume.sideIndexes = static_cast<int>( volume.indexes.size() );
	for ( int f = 0; f < surface.NumFaces(); ++f ) {
		if ( facing[static_cast<size_t>( f )] ) {
			continue;
		}
		const int *tri = &surface.indexes[static_cast<size_t>( f * 3 )];
		const int caps[6] = { tri[2] * 2, tri[1] * 2, tri[0] * 2, tri[0] * 2 + 1, tri[1] * 2 + 1, tri[2] * 2 + 1 };
		volume.indexes.insert( volume.indexes.end(), caps, caps + 6 );
	}
	return volume;
}

void TestKernels() {
	Random random( 31 );
	for ( int round = 0; round < 400; ++round ) {
		const Surface surface = MakeSurface( random, 1 + random.Below( 12 ), 1 + random.Below( 12 ) );
		const Light light = MakeLight( random, surface );
		std::vector<unsigned char> facing( static_cast<size_t>( surface.NumFaces() + 1 ) );
		std::vector<unsigned char> cullBits( static_cast<size_t>( surface.NumVerts() ) );
		CalcFacing( surface, light, facing.data() );
		CalcCullBits( surface, light, cullBits.data() );

		// exactly as large as the kernels are told, for the address sanitizer
		std::vector<int> selected( static_cast<size_t>( surface.NumIndexes() ) );
		for ( int mode = 0; mode < 4; ++mode ) {
			const unsigned char *f = ( mode & 1 ) ? facing.data() : nullptr;
			const unsigned char *c = ( mode & 2 ) ? cullBits.data() : nullptr;
			const std::vector<int> expected = ReferenceSelect( surface, f, c );
			const int count = openq4::InteractionGeo_SelectTriangles( selected.data(), surface.indexes.data(), surface.NumIndexes(), f, c );
			TEST_REQUIRE( count == static_cast<int>( expected.size() ) );
			TEST_REQUIRE( count == 0 || std::memcmp( selected.data(), expected.data(), expected.size() * sizeof( int ) ) == 0 );
		}

		for ( int mode = 0; mode < 2; ++mode ) {
			const unsigned char *c = mode ? cullBits.data() : nullptr;
			const Volume expected = ReferenceVolume( surface, facing, c );
			std::vector<unsigned char> marked = facing;
			const int faces = openq4::InteractionGeo_MarkShadowFaces( marked.data(), surface.indexes.data(), surface.NumIndexes(), c );
			TEST_REQUIRE( faces == expected.faces );
			if ( faces == 0 ) {
				continue;
			}
			std::vector<int> sides( surface.edges.size() * 6 );
			const int numSides = openq4::InteractionGeo_EmitShadowSides( sides.data(), surface.edges.data(),
				static_cast<int>( surface.edges.size() ), marked.data() );
			TEST_REQUIRE( numSides == expected.sideIndexes );
			std::vector<int> caps( static_cast<size_t>( faces ) * 6 );
			const int numCaps = openq4::InteractionGeo_EmitShadowCaps( caps.data(), surface.indexes.data(), surface.NumIndexes(), marked.data() );
			TEST_REQUIRE( numCaps == faces * 6 );
			TEST_REQUIRE( numSides + numCaps == static_cast<int>( expected.indexes.size() ) );
			TEST_REQUIRE( std::memcmp( sides.data(), expected.indexes.data(), static_cast<size_t>( numSides ) * sizeof( int ) ) == 0 );
			TEST_REQUIRE( std::memcmp( caps.data(), expected.indexes.data() + numSides, static_cast<size_t>( numCaps ) * sizeof( int ) ) == 0 );
		}
	}
}

// -------------------------------------------------------------------------
// a view's interactions on workers

struct Interaction {
	const Surface *surface;
	Light light;
	// results, in the frame memory of the thread that ran it
	const int *lit;
	int numLit;
	const int *volume;
	int numVolume;
	int slot;
};

struct Scratch {
	std::vector<unsigned char> facing;
	std::vector<unsigned char> cullBits;
	std::vector<int> selected;
	std::vector<int> sides;
};

void PrepareInteraction( Interaction &inter, Scratch &scratch, openq4::FrameMemoryArenaPool &pool, int slot ) {
	const Surface &surface = *inter.surface;
	scratch.facing.resize( static_cast<size_t>( surface.NumFaces() + 1 ) );
	scratch.cullBits.resize( static_cast<size_t>( surface.NumVerts() ) );
	scratch.selected.resize( static_cast<size_t>( surface.NumIndexes() ) );
	scratch.sides.resize( surface.edges.size() * 6 );
	CalcFacing( surface, inter.light, scratch.facing.data() );
	CalcCullBits( surface, inter.light, scratch.cullBits.data() );

	inter.slot = slot;
	inter.numLit = openq4::InteractionGeo_SelectTriangles( scratch.selected.data(), surface.indexes.data(), surface.NumIndexes(),
		scratch.facing.data(), scratch.cullBits.data() );
	int *lit = static_cast<int *>( pool.Alloc( slot, inter.numLit * static_cast<int>( sizeof( int ) ) ) );
	std::memcpy( lit, scratch.selected.data(), static_cast<size_t>( inter.numLit ) * sizeof( int ) );
	inter.lit = lit;

	const int faces = openq4::InteractionGeo_MarkShadowFaces( scratch.facing.data(), surface.indexes.data(), surface.NumIndexes(), scratch.cullBits.data() );
	const int numSides = openq4::InteractionGeo_EmitShadowSides( scratch.sides.data(), surface.edges.data(),
		static_cast<int>( surface.edges.size() ), scratch.facing.data() );
	inter.numVolume = faces > 0 ? numSides + faces * 6 : 0;
	int *volume = static_cast<int *>( pool.Alloc( slot, inter.numVolume * static_cast<int>( sizeof( int ) ) ) );
	if ( faces > 0 ) {
		std::memcpy( volume, scratch.sides.data(), static_cast<size_t>( numSides ) * sizeof( int ) );
		openq4::InteractionGeo_EmitShadowCaps( volume + numSides, surface.indexes.data(), surface.NumIndexes(), scratch.facing.data() );
	}
	inter.volume = volume;
}

std::uint64_t Commit( const std::vector<Interaction> &interactions ) {
	std::uint64_t hash = 14695981039346656037ULL;
	const auto add = [&]( int value ) {
		hash ^= static_cast<std::uint32_t>( value );
		hash *= 1099511628211ULL;
	};
	for ( const Interaction &inter : interactions ) {
		add( inter.numLit );
		for ( int i = 0; i < inter.numLit; ++i ) {
			add( inter.lit[i] );
		}
		add( inter.numVolume );
		for ( int i = 0; i < inter.numVolume; ++i ) {
			add( inter.volume[i] );
		}
	}
	return hash;
}

struct Wave {
	std::vector<Interaction> *interactions;
	const openq4::parallelBatch_t *batches;
	std::vector<Scratch> *scratch;
	openq4::FrameMemoryArenaPool *pool;
};

void WaveJob( const idFrameJobContext &ctx ) {
	const Wave *wave = static_cast<const Wave *>( ctx.data );
	const int slot = static_cast<int>( ctx.workerIndex );
	for ( int b = ctx.rangeStart; b < ctx.rangeEnd; ++b ) {
		const openq4::parallelBatch_t &batch = wave->batches[b];
		for ( int i = batch.first; i < batch.first + batch.count; ++i ) {
			PrepareInteraction( ( *wave->interactions )[static_cast<size_t>( i )], ( *wave->scratch )[static_cast<size_t>( slot )], *wave->pool, slot );
		}
	}
}

void StartJobs( idJobSystem &jobs ) {
	idJobSystemConfig config;
	config.workerThreads = 8;
	config.foregroundWorkers = 6;
	config.backgroundWorkers = 2;
	config.synchronous = false;
	TEST_REQUIRE( jobs.Initialize( config ) );
}

void TestParallelInteractions() {
	Random random( 99 );
	std::vector<Surface> surfaces;
	for ( int i = 0; i < 24; ++i ) {
		surfaces.push_back( MakeSurface( random, 1 + random.Below( 14 ), 1 + random.Below( 14 ) ) );
	}

	idJobSystem jobs;
	StartJobs( jobs );
	const int workers = static_cast<int>( jobs.GetWorkerThreadCountForLane( idJobLane::FOREGROUND ) );
	TEST_REQUIRE( workers >= 2 );

	// Two pools, as the renderer has two frames: one is rewound while the
	// results in the other may still be read.
	openq4::FrameMemoryArenaPool pools[2];
	openq4::FrameMemoryArenaPool serialPool;
	std::vector<Scratch> scratch( openq4::FrameMemoryArenaPool::kMaxWorkerSlots );
	Scratch serialScratch;
	std::vector<Interaction> kept;
	std::uint64_t keptHash = 0;

	for ( int frame = 0; frame < 60; ++frame ) {
		openq4::FrameMemoryArenaPool &pool = pools[frame & 1];
		pool.Reset();
		serialPool.Reset();

		std::vector<Interaction> parallel( static_cast<size_t>( 1 + random.Below( 300 ) ) );
		for ( Interaction &inter : parallel ) {
			std::memset( &inter, 0, sizeof( inter ) );
			inter.surface = &surfaces[static_cast<size_t>( random.Below( static_cast<int>( surfaces.size() ) ) )];
			inter.light = MakeLight( random, *inter.surface );
		}
		std::vector<Interaction> serial = parallel;
		for ( Interaction &inter : serial ) {
			PrepareInteraction( inter, serialScratch, serialPool, 0 );
		}

		openq4::parallelBatch_t batches[96];
		const int numBatches = openq4::ParallelBatch_Plan( static_cast<int>( parallel.size() ),
			[&]( int i ) { return parallel[static_cast<size_t>( i )].surface->NumIndexes() * 4; }, 1 + random.Below( 20000 ),
			openq4::ParallelBatch_MaxForWorkers( workers, 96 ), batches );
		Wave wave = { &parallel, batches, &scratch, &pool };
		jobs.ParallelForFrame( numBatches, WaveJob, &wave, 1, idJobLane::FOREGROUND );

		TEST_REQUIRE( Commit( parallel ) == Commit( serial ) );
		for ( const Interaction &inter : parallel ) {
			TEST_REQUIRE( inter.numLit == 0 || pool.Contains( inter.lit ) );
			TEST_REQUIRE( inter.numVolume == 0 || pool.Contains( inter.volume ) );
			TEST_REQUIRE( ( reinterpret_cast<std::uintptr_t>( inter.lit ) & 15u ) == 0 );
		}
		// last frame's lists are intact although this frame ran
		if ( !kept.empty() ) {
			TEST_REQUIRE( Commit( kept ) == keptHash );
		}
		keptHash = Commit( parallel );
		kept.swap( parallel );
	}
	jobs.Shutdown( idJobShutdownMode::DRAIN );
}

// -------------------------------------------------------------------------
// streams written by workers into one block

void TestStreamLayout() {
	int used = 0;
	TEST_REQUIRE( openq4::FrameStream_Place( used, 0, 100 ) == -1 && used == 0 );
	TEST_REQUIRE( openq4::FrameStream_Place( used, -5, 100 ) == -1 && used == 0 );
	TEST_REQUIRE( openq4::FrameStream_Place( used, 5, 100 ) == 0 && used == 5 );
	TEST_REQUIRE( openq4::FrameStream_Place( used, 85, 100 ) == -1 && used == 5 );
	TEST_REQUIRE( openq4::FrameStream_Place( used, 84, 100 ) == 16 && used == 100 );
	TEST_REQUIRE( openq4::FrameStream_Place( used, 1, 100 ) == -1 && used == 100 );
	// close to the largest offset nothing wraps around
	used = 0x7ffffff1;
	TEST_REQUIRE( openq4::FrameStream_Place( used, 16, 0x7fffffff ) == -1 && used == 0x7ffffff1 );
	used = 0;
	TEST_REQUIRE( openq4::FrameStream_Place( used, 0x7fffffff, 0x7fffffff ) == 0 && used == 0x7fffffff );

	Random random( 41 );
	for ( int round = 0; round < 500; ++round ) {
		const int limit = 1 + random.Below( 20000 );
		int end = 0;
		used = 0;
		for ( int i = 0; i < 60; ++i ) {
			const int before = used;
			const int bytes = random.Below( 900 ) - 20;
			const int offset = openq4::FrameStream_Place( used, bytes, limit );
			if ( offset < 0 ) {
				TEST_REQUIRE( used == before );
				TEST_REQUIRE( bytes <= 0 || ( before + 15 ) / 16 * 16 + bytes > limit );
				continue;
			}
			TEST_REQUIRE( offset % openq4::FRAME_STREAM_ALIGNMENT == 0 && offset >= end && offset < end + 16 );
			end = offset + bytes;
			TEST_REQUIRE( used == end && end <= limit );
		}
	}
}

struct SkinnedMesh {
	int seed;
	int numVerts;
	std::vector<float> positions;	// written by the worker that has the mesh
	bool wantsPositions;
	bool wantsPairs;
	int positionOffset;				// into the block, -1 = left to the main thread
	int pairOffset;
};

void WritePositions( const SkinnedMesh &mesh, float *out ) {
	std::memcpy( out, mesh.positions.data(), mesh.positions.size() * sizeof( float ) );
}

// the shape of a shadow stream: every vertex once with w 1 and once with w 0
void WritePairs( const SkinnedMesh &mesh, float *out ) {
	for ( int v = 0; v < mesh.numVerts; ++v ) {
		for ( int side = 0; side < 2; ++side ) {
			for ( int axis = 0; axis < 3; ++axis ) {
				*out++ = mesh.positions[static_cast<size_t>( v * 3 + axis )];
			}
			*out++ = side == 0 ? 1.0f : 0.0f;
		}
	}
}

struct SkinWave {
	std::vector<SkinnedMesh> *meshes;
	const openq4::parallelBatch_t *batches;
	unsigned char *block;			// NULL = nothing was reserved
};

void SkinMesh( SkinnedMesh &mesh, unsigned char *block ) {
	Random random( static_cast<std::uint32_t>( mesh.seed ) );
	for ( float &value : mesh.positions ) {
		value = random.Signed();
	}
	if ( block != nullptr && mesh.positionOffset >= 0 ) {
		WritePositions( mesh, reinterpret_cast<float *>( block + mesh.positionOffset ) );
	}
	if ( block != nullptr && mesh.pairOffset >= 0 ) {
		WritePairs( mesh, reinterpret_cast<float *>( block + mesh.pairOffset ) );
	}
}

void SkinJob( const idFrameJobContext &ctx ) {
	const SkinWave *wave = static_cast<const SkinWave *>( ctx.data );
	for ( int b = ctx.rangeStart; b < ctx.rangeEnd; ++b ) {
		for ( int i = wave->batches[b].first; i < wave->batches[b].first + wave->batches[b].count; ++i ) {
			SkinMesh( ( *wave->meshes )[static_cast<size_t>( i )], wave->block );
		}
	}
}

void AddBytes( std::uint64_t &hash, const void *data, size_t bytes ) {
	const unsigned char *p = static_cast<const unsigned char *>( data );
	for ( size_t i = 0; i < bytes; ++i ) {
		hash = ( hash ^ p[i] ) * 1099511628211ULL;
	}
}

// What a frame draws from: the stream in the block, or one the main thread
// makes where there is none.
std::uint64_t CommitStreams( const std::vector<SkinnedMesh> &meshes, const unsigned char *block ) {
	std::uint64_t hash = 14695981039346656037ULL;
	std::vector<float> own;
	for ( const SkinnedMesh &mesh : meshes ) {
		if ( mesh.wantsPositions ) {
			own.resize( mesh.positions.size() );
			const void *stream = own.data();
			if ( block != nullptr && mesh.positionOffset >= 0 ) {
				stream = block + mesh.positionOffset;
			} else {
				WritePositions( mesh, own.data() );
			}
			AddBytes( hash, stream, own.size() * sizeof( float ) );
		}
		if ( mesh.wantsPairs ) {
			own.resize( static_cast<size_t>( mesh.numVerts ) * 8 );
			const void *stream = own.data();
			if ( block != nullptr && mesh.pairOffset >= 0 ) {
				stream = block + mesh.pairOffset;
			} else {
				WritePairs( mesh, own.data() );
			}
			AddBytes( hash, stream, own.size() * sizeof( float ) );
		}
	}
	return hash;
}

void TestParallelStreams() {
	idJobSystem jobs;
	StartJobs( jobs );
	const int workers = static_cast<int>( jobs.GetWorkerThreadCountForLane( idJobLane::FOREGROUND ) );
	Random random( 3 );
	int overflowed = 0;

	for ( int frame = 0; frame < 80; ++frame ) {
		std::vector<SkinnedMesh> meshes( static_cast<size_t>( 2 + random.Below( 120 ) ) );
		const int limit = random.Below( 4 ) == 0 ? 4000 : 0x100000;
		int used = 0;
		for ( SkinnedMesh &mesh : meshes ) {
			mesh.seed = static_cast<int>( random.Next() >> 1 );
			mesh.numVerts = 1 + random.Below( 90 );
			mesh.positions.assign( static_cast<size_t>( mesh.numVerts ) * 3, 0.0f );
			mesh.wantsPositions = random.Below( 3 ) != 0;
			mesh.wantsPairs = random.Below( 3 ) != 0;
			mesh.positionOffset = mesh.wantsPositions
				? openq4::FrameStream_Place( used, mesh.numVerts * 3 * static_cast<int>( sizeof( float ) ), limit ) : -1;
			mesh.pairOffset = mesh.wantsPairs
				? openq4::FrameStream_Place( used, mesh.numVerts * 8 * static_cast<int>( sizeof( float ) ), limit ) : -1;
			overflowed += ( mesh.wantsPairs && mesh.pairOffset < 0 ) ? 1 : 0;
		}
		std::vector<SkinnedMesh> serial = meshes;
		for ( SkinnedMesh &mesh : serial ) {
			SkinMesh( mesh, nullptr );
		}

		// exactly as large as was reserved, for the address sanitizer
		std::vector<unsigned char> block( static_cast<size_t>( used ) );
		unsigned char *memory = ( used > 0 && random.Below( 8 ) != 0 ) ? block.data() : nullptr;
		openq4::parallelBatch_t batches[96];
		const int numBatches = openq4::ParallelBatch_Plan( static_cast<int>( meshes.size() ),
			[&]( int i ) { return meshes[static_cast<size_t>( i )].numVerts; }, 1 + random.Below( 300 ),
			openq4::ParallelBatch_MaxForWorkers( workers, 96 ), batches );
		SkinWave wave = { &meshes, batches, memory };
		jobs.ParallelForFrame( numBatches, SkinJob, &wave, 1, idJobLane::FOREGROUND );
		TEST_REQUIRE( CommitStreams( meshes, memory ) == CommitStreams( serial, nullptr ) );
	}
	TEST_REQUIRE( overflowed > 0 );
	jobs.Shutdown( idJobShutdownMode::DRAIN );
}

// -------------------------------------------------------------------------

double Microseconds( std::chrono::steady_clock::duration elapsed ) {
	return std::chrono::duration<double, std::micro>( elapsed ).count();
}

void SpinJob( const idFrameJobContext &ctx ) {
	const int nanoseconds = *static_cast<const int *>( ctx.data );
	for ( int i = ctx.rangeStart; i < ctx.rangeEnd; ++i ) {
		const auto end = std::chrono::steady_clock::now() + std::chrono::nanoseconds( nanoseconds );
		while ( std::chrono::steady_clock::now() < end ) {
		}
	}
}

void Bench() {
	idJobSystem jobs;
	StartJobs( jobs );
	std::printf( "total us | batches | wave us (median of 400, 2 ms apart)\n" );
	const int totals[] = { 20, 40, 80, 120, 200, 400, 800 };
	for ( int total : totals ) {
		for ( int batches : { 2, 4, 7, 14 } ) {
			int spin = total * 1000 / batches;
			std::vector<double> times;
			for ( int i = 0; i < 400; ++i ) {
				std::this_thread::sleep_for( std::chrono::milliseconds( 2 ) );
				const auto start = std::chrono::steady_clock::now();
				jobs.ParallelForFrame( batches, SpinJob, &spin, 1, idJobLane::FOREGROUND );
				times.push_back( Microseconds( std::chrono::steady_clock::now() - start ) );
			}
			std::sort( times.begin(), times.end() );
			std::printf( "%8d | %7d | %7.1f p95 %7.1f\n", total, batches, times[200], times[380] );
		}
	}
	jobs.Shutdown( idJobShutdownMode::DRAIN );

	Random random( 5 );
	const Surface surface = MakeSurface( random, 40, 30 );
	openq4::FrameMemoryArenaPool pool;
	Scratch scratch;
	std::vector<Interaction> interactions( 256 );
	for ( Interaction &inter : interactions ) {
		inter.surface = &surface;
		inter.light = MakeLight( random, surface );
	}
	const auto start = std::chrono::steady_clock::now();
	for ( int round = 0; round < 40; ++round ) {
		pool.Reset();
		for ( Interaction &inter : interactions ) {
			PrepareInteraction( inter, scratch, pool, 0 );
		}
	}
	const double us = Microseconds( std::chrono::steady_clock::now() - start );
	std::printf( "one interaction with its volume: %.3f ns per index\n", us * 1000.0 / ( 40.0 * 256.0 * surface.NumIndexes() ) );
}

} // namespace

int main( int argc, char **argv ) {
	if ( argc > 1 && std::strcmp( argv[1], "--bench" ) == 0 ) {
		Bench();
		return 0;
	}
	TestBatchPlan();
	TestKernels();
	TestParallelInteractions();
	TestStreamLayout();
	TestParallelStreams();
	std::printf( "FrontEndPrepTest passed\n" );
	return 0;
}
