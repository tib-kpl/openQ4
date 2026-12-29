// Copyright (C) 2026 DarkMatter Productions
//

// Single-threaded cost of the transparency batching stages on repeatable
// primitive sets, or on sets recorded in the game with
// "rendererTransparencyStatus capture".
//
//   openq4-transparency-batch-benchmark [--iterations N] [capture.tbq ...]
//
// Reports the fastest tenth of the runs, which other load on the machine
// disturbs least, and the median.

#include "src/renderer/TransparencyBatchCapture.h"
#include "src/renderer/TransparencyBatchCore.h"
#include "tools/tests/native/TransparencyQuadSets.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

using namespace openq4::transparency;

struct Scene_t {
	std::string						name;
	float							worldView[16];
	float							worldViewProj[16];
	std::vector<InputPrimitive_t>	prims;		// in band order
	std::vector<int>				bandEnds;
};

static double NowUs() {
	return std::chrono::duration<double, std::micro>( std::chrono::steady_clock::now().time_since_epoch() ).count();
}

static double Percentile( std::vector<double> &values, double p ) {
	std::sort( values.begin(), values.end() );
	return values[static_cast<size_t>( p * static_cast<double>( values.size() - 1u ) )];
}

static bool LoadCapture( const char *path, Scene_t &scene ) {
	std::FILE *f = std::fopen( path, "rb" );
	if ( f == nullptr ) {
		std::fprintf( stderr, "cannot open %s\n", path );
		return false;
	}
	CaptureHeader_t header;
	bool ok = std::fread( &header, sizeof( header ), 1, f ) == 1
		&& std::memcmp( header.magic, CAPTURE_MAGIC, sizeof( header.magic ) ) == 0
		&& header.primCount > 0 && header.primCount < ( 1 << 22 );
	uint32_t band = 0u;
	for ( int i = 0; ok && i < header.primCount; ++i ) {
		CapturePrim_t r;
		ok = std::fread( &r, sizeof( r ), 1, f ) == 1;
		if ( !ok ) {
			break;
		}
		if ( i > 0 && r.band != band ) {
			scene.bandEnds.push_back( i );
		}
		band = r.band;
		InputPrimitive_t p = {};
		for ( int v = 0; v < 4; ++v ) {
			std::memcpy( p.verts[v].xyz, r.xyz[v], sizeof( r.xyz[v] ) );
			std::memcpy( p.verts[v].color, r.color[v], sizeof( r.color[v] ) );
		}
		p.stateKey = r.stateIndex;
		p.stateIndex = r.stateIndex;
		p.sourceSurfIndex = r.sourceSurfIndex;
		p.sourcePrimIndex = r.sourcePrimIndex;
		p.stream = ( r.stream == STREAM_EMISSIVE ) ? STREAM_EMISSIVE : STREAM_ABSORBING;
		p.vertCount = ( r.vertCount == 4u ) ? 4u : 3u;
		p.fadeMode = static_cast<TransparencyFadeMode_t>( r.fadeMode & 3u );
		p.avgAlpha = r.avgAlpha;
		scene.prims.push_back( p );
	}
	std::fclose( f );
	if ( !ok ) {
		std::fprintf( stderr, "%s is not a complete capture\n", path );
		return false;
	}
	scene.bandEnds.push_back( header.primCount );
	std::memcpy( scene.worldView, header.worldView, sizeof( scene.worldView ) );
	std::memcpy( scene.worldViewProj, header.worldViewProj, sizeof( scene.worldViewProj ) );
	scene.name = path;
	const size_t slash = scene.name.find_last_of( "/\\" );
	if ( slash != std::string::npos ) {
		scene.name.erase( 0, slash + 1 );
	}
	return true;
}

static Scene_t MakeScene( const char *name, const transparencySets::EmitterSet_t &set ) {
	Scene_t scene;
	scene.name = name;
	transparencySets::BuildCamera( scene.worldView, scene.worldViewProj );
	scene.prims = transparencySets::MakeEmitters( set );
	scene.bandEnds.push_back( static_cast<int>( scene.prims.size() ) );
	return scene;
}

static void Measure( const Scene_t &scene, int width, int height, int tileSize, SimdLevel_t level, bool cap, int iterations ) {
	BatchConfig_t cfg;
	cfg.enableBatching = true;
	cfg.enableOverdrawCap = cap;
	cfg.viewportWidth = width;
	cfg.viewportHeight = height;
	cfg.tileSize = tileSize;
	cfg.maxLayersPerTile = 8;
	cfg.minTileCoverage = 0.20f;
	cfg.opacityCutoff = 0.96f;
	cfg.parallelThreshold = 1 << 30;
	cfg.exactTileStats = false;
	cfg.simdLevel = level;

	const int count = static_cast<int>( scene.prims.size() );
	TransparencyBatchWorkspace_t ws;
	// Fills the workspace's position and attribute arrays.
	BuildTransparencyBatches( scene.prims.data(), count, scene.worldView, scene.worldViewProj, cfg, ws );
	const PrimitiveSet_t set = { ws.inputPositions.data(), ws.inputAttributes.data(), count };
	std::vector<BatchVertex_t> verts( static_cast<size_t>( count ) * 16u + 65536u );
	std::vector<uint32_t> indexes( verts.size() * 3u );

	enum { PROJECT, ESTIMATE, PLAN, EMIT, TOTAL, STAGES };
	std::vector<double> times[STAGES];
	CapEstimate_t estimate;
	int survivors = 0;
	int clipped = 0;
	double fill = 0.0;
	double drawnFill = 0.0;
	for ( int it = 0; it < iterations; ++it ) {
		const double start = NowUs();
		BeginTransparencyView( scene.worldView, scene.worldViewProj, cfg, count, ws );
		ProjectTransparencyPrims( set, 0, count, ws );
		const double projected = NowUs();
		estimate.Clear();
		int begin = 0;
		for ( const int end : scene.bandEnds ) {
			EstimateTransparencyCap( begin, end, ws, estimate );
			begin = end;
		}
		const double estimated = NowUs();
		double planUs = 0.0;
		double emitUs = 0.0;
		survivors = 0;
		clipped = 0;
		fill = 0.0;
		drawnFill = 0.0;
		begin = 0;
		for ( const int end : scene.bandEnds ) {
			const double planStart = NowUs();
			PlanTransparencyBatches( set, begin, end, cap ? 0 : -1, ws, [&scene]( uint32_t primIndex, BatchVertex_t out[4] ) {
				std::memcpy( out, scene.prims[primIndex].verts, sizeof( scene.prims[primIndex].verts ) );
			} );
			const double planned = NowUs();
			if ( ws.emittedVerts > verts.size() ) {
				verts.resize( ws.emittedVerts );
			}
			const size_t indexNeed = std::max( ws.emittedIndexes[0], ws.emittedIndexes[1] );
			if ( indexNeed > indexes.size() ) {
				indexes.resize( indexNeed );
			}
			BatchVertex_t *out = verts.data();
			EmitTransparencyVertices( ws,
				[&scene, out]( uint32_t primIndex, uint32_t vertCount, uint32_t baseVert, uint32_t ) {
					std::memcpy( out + baseVert, scene.prims[primIndex].verts, vertCount * sizeof( BatchVertex_t ) );
				},
				[out]( const BatchVertex_t *src, uint32_t vertCount, uint32_t baseVert ) {
					std::memcpy( out + baseVert, src, vertCount * sizeof( BatchVertex_t ) );
				},
				SerialParallelFor_t() );
			EmitTransparencyIndexes( ws, STREAM_ABSORBING, indexes.data() );
			EmitTransparencyIndexes( ws, STREAM_EMISSIVE, indexes.data() );
			planUs += planned - planStart;
			emitUs += NowUs() - planned;
			survivors += ws.stats.survivingPrims;
			clipped += ws.stats.clippedPrims;
			fill += ws.stats.uncappedScreenPixels;
			drawnFill += ws.stats.emittedScreenPixels;
			begin = end;
		}
		times[PROJECT].push_back( projected - start );
		times[ESTIMATE].push_back( estimated - projected );
		times[PLAN].push_back( planUs );
		times[EMIT].push_back( emitUs );
		times[TOTAL].push_back( NowUs() - start );
	}

	const double screens = static_cast<double>( width ) * static_cast<double>( height );
	std::printf( "%-22s %5d prims %4dp %-6s cap=%d | p10 %7.1f us median %7.1f us | project %6.1f estimate %5.1f plan %6.1f emit %6.1f"
		" | drawn %d cut %d, fill %.1f -> %.1f screens (estimate %.1f)\n",
		scene.name.c_str(), count, height, detail::SimdLevelName( level ), cap ? 1 : 0,
		Percentile( times[TOTAL], 0.1 ), Percentile( times[TOTAL], 0.5 ),
		Percentile( times[PROJECT], 0.1 ), Percentile( times[ESTIMATE], 0.1 ),
		Percentile( times[PLAN], 0.1 ), Percentile( times[EMIT], 0.1 ),
		survivors, clipped, fill / screens, drawnFill / screens, ( fill - estimate.savedAreaPx ) / screens );
}

} // namespace

int main( int argc, char **argv ) {
	int iterations = 500;
	std::vector<Scene_t> scenes;
	for ( int i = 1; i < argc; ++i ) {
		if ( std::strcmp( argv[i], "--iterations" ) == 0 && i + 1 < argc ) {
			iterations = std::max( std::atoi( argv[++i] ), 1 );
			continue;
		}
		Scene_t scene;
		if ( !LoadCapture( argv[i], scene ) ) {
			return EXIT_FAILURE;
		}
		scenes.push_back( scene );
	}
	if ( scenes.empty() ) {
		scenes.push_back( MakeScene( "dense effects", { 11u, 18, 1884, 180.0f, 900.0f, 40.0f, 110.0f, 60.0f } ) );
		scenes.push_back( MakeScene( "combat", { 23u, 24, 1750, 250.0f, 1400.0f, 16.0f, 70.0f, 40.0f } ) );
		scenes.push_back( MakeScene( "ordinary", { 37u, 5, 90, 500.0f, 1600.0f, 8.0f, 28.0f, 20.0f } ) );
	}
	for ( const Scene_t &scene : scenes ) {
		for ( int size = 0; size < 2; ++size ) {
			const int width = size ? 2560 : 1280;
			const int height = size ? 1440 : 720;
			const int tileSize = size ? 128 : 64;
			for ( int level = SIMD_LEVEL_SCALAR; level <= SIMD_LEVEL_AVX2; ++level ) {
				if ( detail::ResolveSimdLevel( static_cast<SimdLevel_t>( level ) ) == level ) {
					Measure( scene, width, height, tileSize, static_cast<SimdLevel_t>( level ), true, iterations );
				}
			}
			Measure( scene, width, height, tileSize, SIMD_LEVEL_AUTO, false, iterations );
		}
	}
	return EXIT_SUCCESS;
}
