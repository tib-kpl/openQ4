// Copyright (C) 2026 DarkMatter Productions
// Native test for the software occlusion core (OcclusionCullingCore.h): what it
// calls hidden is checked against rays traced independently through the same
// triangles, and every way a wall can fail to hide a box is tried on its own.

#include "../../../src/renderer/OcclusionCullingCore.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

using namespace openq4::occlusion;

namespace {

int g_passed = 0;
const char *g_case = "init";

void Require( bool cond, const char *msg ) {
	if ( !cond ) {
		std::fprintf( stderr, "OcclusionCullingCoreTest [%s]: %s\n", g_case, msg );
		std::exit( 1 );
	}
}

struct random_t {
	uint32_t	state;
	float	Range( float lo, float hi ) {
		state ^= state << 13;
		state ^= state >> 17;
		state ^= state << 5;
		return lo + ( hi - lo ) * static_cast<float>( state & 0xFFFFFFu ) / 16777216.0f;
	}
};

struct vec_t {
	float	v[ 3 ];
};

const auto g_allDrawn = []( int, const float ( & )[ 3 ][ 3 ] ) { return true; };

// The tests look along +x with +y to the left and +z up.
OcclusionView_t LookAlongX( float x = 0.0f, float y = 0.0f, float z = 0.0f ) {
	OcclusionView_t view = { { x, y, z }, { 1.0f, 0.0f, 0.0f }, 3.5f };
	return view;
}

void Window( float left, float right, float down, float up, float planes[ 4 ][ 3 ] ) {
	// tangents of the window's edges about the view axis
	const float p[ 4 ][ 3 ] = { { left, -1.0f, 0.0f }, { right, 1.0f, 0.0f }, { down, 0.0f, 1.0f }, { up, 0.0f, -1.0f } };
	std::memcpy( planes, p, sizeof( p ) );
}

OcclusionBox_t MakeBox( float x, float y, float z, float half, float yaw = 0.0f ) {
	OcclusionBox_t box = {};
	box.center[ 0 ] = x;
	box.center[ 1 ] = y;
	box.center[ 2 ] = z;
	box.axis[ 0 ][ 0 ] = box.axis[ 1 ][ 1 ] = std::cos( yaw );
	box.axis[ 0 ][ 1 ] = std::sin( yaw );
	box.axis[ 1 ][ 0 ] = -std::sin( yaw );
	box.axis[ 2 ][ 2 ] = 1.0f;
	box.extents[ 0 ] = box.extents[ 1 ] = box.extents[ 2 ] = half;
	return box;
}

// The draws stand in a list, which has an order; arguments of a call have none.
OcclusionBox_t RandomBox( random_t &rng, float nearX, float farX, float y, float z, float half, float yaw ) {
	const float at[ 5 ] = { rng.Range( nearX, farX ), rng.Range( -y, y ), rng.Range( -z, z ), rng.Range( 1.0f, half ), rng.Range( 0.0f, yaw ) };
	return MakeBox( at[ 0 ], at[ 1 ], at[ 2 ], at[ 3 ], at[ 4 ] );
}

template<class drawnFn_t>
bool Hidden( const OccluderMesh_t &mesh, const OcclusionView_t &view, OcclusionBox_t box, const drawnFn_t &drawn,
		OcclusionScratch_t &scratch, OcclusionCone_t *coneOut = NULL, OcclusionBox_t *boxOut = NULL ) {
	float window[ 4 ][ 3 ];
	Window( 1.0f, 1.0f, 0.75f, 0.75f, window );
	PadBox( view.eye, box );
	OcclusionCone_t cone;
	if ( BuildCone( view, box, window, cone ) != OCC_CONE_OK ) {
		return false;
	}
	if ( coneOut != NULL ) {
		*coneOut = cone;
		*boxOut = box;
	}
	int seed = -1;
	bool searched = false;
	const bool hidden = BoxHidden( mesh, view, box, cone, seed, true, drawn, scratch, searched );
	Require( searched, "a query without a seed has to search" );
	if ( hidden ) {
		// The triangle that proved it proves it again without a search.
		Require( BoxHidden( mesh, view, box, cone, seed, false, drawn, scratch, searched ) && !searched,
			"a remembered seed gives another answer" );
	}
	return hidden;
}

bool Hidden( const OccluderMesh_t &mesh, const OcclusionView_t &view, const OcclusionBox_t &box ) {
	OcclusionScratch_t scratch;
	return Hidden( mesh, view, box, g_allDrawn, scratch );
}

// A quad facing the viewer who looks along +x, in the plane x = depth.
void AddWall( OccluderMesh_t &mesh, float depth, float y0, float y1, float z0, float z1, int surface = 0 ) {
	const float a[ 3 ] = { depth, y0, z0 };
	const float b[ 3 ] = { depth, y0, z1 };
	const float c[ 3 ] = { depth, y1, z1 };
	const float d[ 3 ] = { depth, y1, z0 };
	mesh.AddTriangle( a, b, c, surface );
	mesh.AddTriangle( a, c, d, surface );
}

void AddQuad( OccluderMesh_t &mesh, const vec_t &a, const vec_t &b, const vec_t &c, const vec_t &d, int surface = 0 ) {
	mesh.AddTriangle( a.v, b.v, c.v, surface );
	mesh.AddTriangle( a.v, c.v, d.v, surface );
}

// A closed box whose outside is drawn.
void AddBlock( OccluderMesh_t &mesh, const float mins[ 3 ], const float maxs[ 3 ], int surface = 0 ) {
	vec_t p[ 8 ];
	for ( int i = 0; i < 8; i++ ) {
		for ( int k = 0; k < 3; k++ ) {
			p[ i ].v[ k ] = ( i & ( 1 << k ) ) ? maxs[ k ] : mins[ k ];
		}
	}
	AddQuad( mesh, p[ 0 ], p[ 4 ], p[ 6 ], p[ 2 ], surface );
	AddQuad( mesh, p[ 1 ], p[ 3 ], p[ 7 ], p[ 5 ], surface );
	AddQuad( mesh, p[ 0 ], p[ 1 ], p[ 5 ], p[ 4 ], surface );
	AddQuad( mesh, p[ 2 ], p[ 6 ], p[ 7 ], p[ 3 ], surface );
	AddQuad( mesh, p[ 0 ], p[ 2 ], p[ 3 ], p[ 1 ], surface );
	AddQuad( mesh, p[ 4 ], p[ 5 ], p[ 7 ], p[ 6 ], surface );
}

void TestMeshLinks( void ) {
	g_case = "mesh links";
	OccluderMesh_t mesh;
	const float mins[ 3 ] = { 0.0f, 0.0f, 0.0f };
	const float maxs[ 3 ] = { 8.0f, 16.0f, 32.0f };
	AddBlock( mesh, mins, maxs );
	mesh.Finish();
	Require( mesh.NumTris() == 12 && mesh.NumVerts() == 8, "a block welds to 8 vertices" );
	Require( mesh.NumOpenEdges() == 0, "a block has no open edge" );
	for ( int t = 0; t < mesh.NumTris(); t++ ) {
		for ( int e = 0; e < 3; e++ ) {
			const int twin = mesh.Tri( t ).twin[ e ];
			Require( twin >= 0 && mesh.Tri( twin / 3 ).twin[ twin % 3 ] == t * 3 + e, "links lead back" );
			Require( mesh.Tri( t ).verts[ e ] == mesh.Tri( twin / 3 ).verts[ ( twin % 3 + 1 ) % 3 ], "links join one edge" );
		}
	}

	// Two blocks that share an edge: four triangles on it, two each way.
	OccluderMesh_t touching;
	const float mins2[ 3 ] = { 8.0f, 16.0f, 0.0f };
	const float maxs2[ 3 ] = { 16.0f, 24.0f, 32.0f };
	AddBlock( touching, mins, maxs );
	AddBlock( touching, mins2, maxs2 );
	touching.Finish();
	Require( touching.NumVerts() == 14 && touching.NumOpenEdges() == 0, "an edge with balanced triangles is closed" );

	OccluderMesh_t bad;
	const float nan[ 3 ] = { std::nanf( "" ), 0.0f, 0.0f };
	const float zero[ 3 ] = { 0.0f, 0.0f, 0.0f };
	const float negativeZero[ 3 ] = { -0.0f, 0.0f, -0.0f };
	const float one[ 3 ] = { 1.0f, 0.0f, 0.0f };
	const float two[ 3 ] = { 0.0f, 1.0f, 0.0f };
	bad.AddTriangle( nan, one, two, 0 );
	bad.AddTriangle( zero, one, one, 0 );
	Require( bad.NumTris() == 0, "bad and folded triangles are left out" );
	bad.AddTriangle( zero, one, two, 0 );
	bad.AddTriangle( negativeZero, two, one, 0 );
	bad.Finish();
	Require( bad.NumTris() == 2 && bad.NumOpenEdges() == 0, "both zeros are one position" );

	OccluderMesh_t none;
	none.Finish();
	Require( !Hidden( none, LookAlongX(), MakeBox( 100.0f, 0.0f, 0.0f, 4.0f ) ), "an empty mesh hides nothing" );
	g_passed++;
}

void TestOneWall( void ) {
	g_case = "one wall";
	OccluderMesh_t mesh;
	AddWall( mesh, 100.0f, -50.0f, 50.0f, -50.0f, 50.0f );
	mesh.Finish();
	Require( Hidden( mesh, LookAlongX(), MakeBox( 200.0f, 0.0f, 0.0f, 10.0f ) ), "a box behind the wall is hidden" );
	Require( Hidden( mesh, LookAlongX(), MakeBox( 200.0f, 13.0f, -21.0f, 10.0f, 0.7f ) ), "a turned box behind the wall is hidden" );
	Require( !Hidden( mesh, LookAlongX(), MakeBox( 50.0f, 0.0f, 0.0f, 10.0f ) ), "a box in front is seen" );
	Require( !Hidden( mesh, LookAlongX(), MakeBox( 100.0f, 0.0f, 0.0f, 10.0f ) ), "a box in the wall is seen" );
	Require( !Hidden( mesh, LookAlongX(), MakeBox( 109.0f, 0.0f, 0.0f, 10.0f ) ), "a box through the wall is seen" );
	Require( !Hidden( mesh, LookAlongX(), MakeBox( 200.0f, 95.0f, 0.0f, 10.0f ) ), "a box past the edge is seen" );
	Require( !Hidden( mesh, LookAlongX(), MakeBox( 200.0f, 91.0f, 0.0f, 10.0f ) ), "a box cut by the edge is seen" );
	Require( !Hidden( mesh, LookAlongX( 100.0f, 0.0f, 0.0f ), MakeBox( 200.0f, 0.0f, 0.0f, 10.0f ) ), "an eye in the wall sees" );
	Require( !Hidden( mesh, LookAlongX( 97.0f, 0.0f, 0.0f ), MakeBox( 200.0f, 0.0f, 0.0f, 10.0f ) ),
		"a wall nearer than the near plane is not drawn" );
	Require( Hidden( mesh, LookAlongX( 90.0f, 0.0f, 0.0f ), MakeBox( 200.0f, 0.0f, 0.0f, 10.0f ) ), "a near wall hides" );
	Require( !Hidden( mesh, LookAlongX(), MakeBox( 4.0f, 0.0f, 0.0f, 10.0f ) ), "a box around the eye is seen" );

	// The rasterizer moves vertices to a grid, so an edge half a pixel (of a view
	// 1280 wide) past the outline does not cover it for certain.
	const float outline = 100.0f * 10.0f / 190.0f;
	for ( int i = 0; i < 2; i++ ) {
		OccluderMesh_t tight;
		AddWall( tight, 100.0f, -50.0f, outline + ( i == 0 ? 0.08f : 2.0f ), -50.0f, 50.0f );
		tight.Finish();
		Require( Hidden( tight, LookAlongX(), MakeBox( 200.0f, 0.0f, 0.0f, 10.0f ) ) == ( i == 1 ), "the outline has a margin" );
	}

	OcclusionScratch_t scratch;
	Require( !Hidden( mesh, LookAlongX(), MakeBox( 200.0f, 0.0f, 0.0f, 10.0f ), []( int, const float ( & )[ 3 ][ 3 ] ) { return false; }, scratch ),
		"a wall that is not drawn hides nothing" );

	// Seen from behind, the wall is not there.
	OcclusionView_t behind = LookAlongX( 300.0f, 0.0f, 0.0f );
	behind.forward[ 0 ] = -1.0f;
	float window[ 4 ][ 3 ] = { { -1.0f, -1.0f, 0.0f }, { -1.0f, 1.0f, 0.0f }, { -0.75f, 0.0f, 1.0f }, { -0.75f, 0.0f, -1.0f } };
	OcclusionBox_t box = MakeBox( 20.0f, 0.0f, 0.0f, 5.0f );
	PadBox( behind.eye, box );
	OcclusionCone_t cone;
	Require( BuildCone( behind, box, window, cone ) == OCC_CONE_OK, "the box is in the window" );
	int seed = -1;
	bool searched;
	Require( !BoxHidden( mesh, behind, box, cone, seed, true, g_allDrawn, scratch, searched ), "the back of a wall hides nothing" );
	seed = 0;
	Require( !BoxHidden( mesh, behind, box, cone, seed, true, g_allDrawn, scratch, searched ), "nor as a seed" );
	seed = 12345;
	Require( !BoxHidden( mesh, behind, box, cone, seed, true, g_allDrawn, scratch, searched ), "a stale seed is ignored" );
	g_passed++;
}

void TestGaps( void ) {
	g_case = "gaps";
	OcclusionScratch_t scratch;
	int joined = 0;
	for ( int i = 0; i < 400; i++ ) {
		// Walls that meet at one line, or leave a gap down to the last bit of a
		// float between them.
		const float y = -20.0f + 0.1f * static_cast<float>( i );
		const float gap = i % 4 == 0 ? 0.0f : ( i % 4 == 1 ? 0.2f : ( i % 4 == 2 ? 0.01f : std::nextafter( y, 100.0f ) - y ) );
		OccluderMesh_t mesh;
		AddWall( mesh, 100.0f, -300.0f, y, -200.0f, 200.0f, 0 );
		AddWall( mesh, 100.0f, y + gap, 300.0f, -200.0f, 200.0f, 1 );
		mesh.Finish();
		const bool hidden = Hidden( mesh, LookAlongX(), MakeBox( 200.0f, y * 2.0f, 0.0f, 10.0f ), g_allDrawn, scratch );
		Require( gap == 0.0f || !hidden, "a box behind a gap is seen" );
		joined += gap == 0.0f && hidden ? 1 : 0;
	}
	Require( joined == 100, "walls that share their edge hide as one" );

	// The same line, but one wall has a vertex on it that the other lacks. The
	// rasterizer may leave a pixel open there.
	OccluderMesh_t mesh;
	AddWall( mesh, 100.0f, -300.0f, 0.0f, -200.0f, 200.0f );
	AddWall( mesh, 100.0f, 0.0f, 300.0f, -200.0f, 0.0f );
	AddWall( mesh, 100.0f, 0.0f, 300.0f, 0.0f, 200.0f );
	mesh.Finish();
	Require( !Hidden( mesh, LookAlongX(), MakeBox( 200.0f, 0.0f, 0.0f, 10.0f ) ), "an unmatched vertex leaves the line open" );
	Require( Hidden( mesh, LookAlongX(), MakeBox( 200.0f, 100.0f, 0.0f, 10.0f ) ), "beside it the walls hide" );
	g_passed++;
}

void TestFolds( void ) {
	g_case = "folds";
	// A beam that stands out from a wall. The wall is cut away behind the beam,
	// and one side of the beam is turned from the eye.
	for ( int side = -1; side <= 1; side++ ) {
		OccluderMesh_t mesh;
		const float z0 = -200.0f, z1 = 200.0f;
		AddWall( mesh, 100.0f, -200.0f, -5.0f, z0, z1, 0 );
		AddWall( mesh, 100.0f, 5.0f, 200.0f, z0, z1, 0 );
		AddWall( mesh, 80.0f, -5.0f, 5.0f, z0, z1, 1 );
		const vec_t a = { { 100.0f, -5.0f, z0 } }, b = { { 100.0f, -5.0f, z1 } }, c = { { 80.0f, -5.0f, z1 } }, d = { { 80.0f, -5.0f, z0 } };
		const vec_t e = { { 80.0f, 5.0f, z0 } }, f = { { 80.0f, 5.0f, z1 } }, g = { { 100.0f, 5.0f, z1 } }, h = { { 100.0f, 5.0f, z0 } };
		AddQuad( mesh, a, b, c, d, 2 );
		AddQuad( mesh, e, f, g, h, 2 );
		mesh.Finish();
		const OcclusionView_t view = LookAlongX( 0.0f, side * 60.0f, 0.0f );
		Require( Hidden( mesh, view, MakeBox( 200.0f, side * -60.0f, 0.0f, 20.0f ) ), "a beam does not open the wall" );
	}

	// A free-standing block hides what is inside its outline and nothing more.
	OccluderMesh_t block;
	const float mins[ 3 ] = { 100.0f, -30.0f, -30.0f };
	const float maxs[ 3 ] = { 140.0f, 30.0f, 30.0f };
	AddBlock( block, mins, maxs );
	block.Finish();
	Require( Hidden( block, LookAlongX(), MakeBox( 300.0f, 0.0f, 0.0f, 20.0f ) ), "a block hides" );
	Require( !Hidden( block, LookAlongX(), MakeBox( 300.0f, 90.0f, 0.0f, 20.0f ) ), "not past its outline" );
	Require( !Hidden( block, LookAlongX( 120.0f, 0.0f, 0.0f ), MakeBox( 300.0f, 0.0f, 0.0f, 20.0f ) ), "not from inside" );

	// The outline is covered by a wall behind the block that is not joined to it.
	AddWall( block, 200.0f, -400.0f, 400.0f, -400.0f, 400.0f );
	block.Finish();
	Require( Hidden( block, LookAlongX(), MakeBox( 300.0f, 90.0f, 0.0f, 20.0f ) ), "the wall behind it hides the rest" );
	g_passed++;
}

void TestScissor( void ) {
	g_case = "scissor";
	// A view of 960 by 720 pixels along +x whose edges have the tangents of Window( 1, 1, 0.75, 0.75 ).
	static constexpr float WIDTH = 960.0f, HEIGHT = 720.0f;
	static const float rows[ 3 ][ 3 ] = { { 0.0f, -1.0f, 0.0f }, { 0.0f, 0.0f, 1.0f / 0.75f }, { 1.0f, 0.0f, 0.0f } };
	const OcclusionPixels_t whole = { 0, 0, 959, 719 };

	// Two walls that share an edge, seen on the line of pixel 624.6. The one on
	// the left is drawn in a rectangle that ends before that pixel or behind it.
	const float edge = -100.0f * ( 624.6f / 480.0f - 1.0f );
	OccluderMesh_t mesh;
	AddWall( mesh, 100.0f, edge, 300.0f, -200.0f, 200.0f, 1 );
	AddWall( mesh, 100.0f, -300.0f, edge, -200.0f, 200.0f, 0 );
	mesh.Finish();
	OcclusionScratch_t scratch;
	const OcclusionBox_t behind = MakeBox( 200.0f, edge * 2.0f, 0.0f, 10.0f );
	const auto hidden = [&]( int x2, int y1, int y2 ) {
		const OcclusionPixels_t left = { 0, y1, x2, y2 };
		return Hidden( mesh, LookAlongX(), behind, [&]( int surface, const float ( &rel )[ 3 ][ 3 ] ) {
			return TriangleDrawnWithin( rows, WIDTH, HEIGHT, rel, whole, surface == 1 ? left : whole ); }, scratch );
	};
	Require( hidden( 624, 0, 719 ), "a rectangle that holds the wall is as good as the whole view" );
	Require( !hidden( 623, 0, 719 ), "a column that the rectangle leaves out shows what is behind" );
	Require( !hidden( 624, 1, 719 ) && !hidden( 624, 0, 718 ), "and so does a row" );

	random_t rng = { 99u };
	int accepted = 0, rejected = 0;
	for ( int i = 0; i < 20000; i++ ) {
		float rel[ 3 ][ 3 ];
		int touched[ 4 ] = { 1 << 20, 1 << 20, -( 1 << 20 ), -( 1 << 20 ) };
		for ( auto &v : rel ) {
			v[ 0 ] = rng.Range( i % 8 == 0 ? -50.0f : 20.0f, 400.0f );
			v[ 1 ] = rng.Range( -200.0f, 200.0f );
			v[ 2 ] = rng.Range( -200.0f, 200.0f );
		}
		const float corner[ 4 ] = { rng.Range( 0.0f, 959.0f ), rng.Range( 0.0f, 719.0f ), rng.Range( 0.0f, 959.0f ), rng.Range( 0.0f, 719.0f ) };
		const float cut[ 4 ] = { rng.Range( 0.0f, 480.0f ), rng.Range( 0.0f, 360.0f ), rng.Range( 480.0f, 959.0f ), rng.Range( 360.0f, 719.0f ) };
		const OcclusionPixels_t wanted = { static_cast<int>( (std::min)( corner[ 0 ], corner[ 2 ] ) ), static_cast<int>( (std::min)( corner[ 1 ], corner[ 3 ] ) ),
			static_cast<int>( (std::max)( corner[ 0 ], corner[ 2 ] ) ), static_cast<int>( (std::max)( corner[ 1 ], corner[ 3 ] ) ) };
		const OcclusionPixels_t drawn = { static_cast<int>( cut[ 0 ] ), static_cast<int>( cut[ 1 ] ), static_cast<int>( cut[ 2 ] ), static_cast<int>( cut[ 3 ] ) };
		const bool within = TriangleDrawnWithin( rows, WIDTH, HEIGHT, rel, wanted, drawn );
		for ( int k = 0; k < 40; k++ ) {
			// corners first, then points inside
			float a = k < 3 ? ( k == 0 ? 1.0f : 0.0f ) : rng.Range( 0.0f, 1.0f );
			float b = k < 3 ? ( k == 1 ? 1.0f : 0.0f ) : rng.Range( 0.0f, 1.0f );
			if ( a + b > 1.0f ) {
				a = 1.0f - a;
				b = 1.0f - b;
			}
			float p[ 3 ];
			for ( int c = 0; c < 3; c++ ) {
				p[ c ] = rel[ 0 ][ c ] * a + rel[ 1 ][ c ] * b + rel[ 2 ][ c ] * ( 1.0f - a - b );
			}
			if ( p[ 0 ] < 0.1f ) {
				continue;
			}
			const int x = static_cast<int>( std::floor( ( -p[ 1 ] / p[ 0 ] + 1.0f ) * 480.0f ) );
			const int y = static_cast<int>( std::floor( ( p[ 2 ] / p[ 0 ] / 0.75f + 1.0f ) * 360.0f ) );
			touched[ 0 ] = (std::min)( touched[ 0 ], x );
			touched[ 1 ] = (std::min)( touched[ 1 ], y );
			touched[ 2 ] = (std::max)( touched[ 2 ], x );
			touched[ 3 ] = (std::max)( touched[ 3 ], y );
			if ( x >= wanted.x1 && x <= wanted.x2 && y >= wanted.y1 && y <= wanted.y2 ) {
				Require( !within || ( x >= drawn.x1 && x <= drawn.x2 && y >= drawn.y1 && y <= drawn.y2 ), "a pixel outside the rectangle was called drawn" );
			}
		}
		accepted += within ? 1 : 0;
		rejected += within ? 0 : 1;
		if ( (std::min)( rel[ 0 ][ 0 ], (std::min)( rel[ 1 ][ 0 ], rel[ 2 ][ 0 ] ) ) > 1.0f ) {
			const OcclusionPixels_t roomy = { touched[ 0 ] - 1, touched[ 1 ] - 1, touched[ 2 ] + 1, touched[ 3 ] + 1 };
			Require( TriangleDrawnWithin( rows, WIDTH, HEIGHT, rel, wanted, roomy ), "a rectangle around the triangle was refused" );
		}
	}
	Require( accepted > 1000 && rejected > 1000, "both answers are reached" );
	g_passed++;
}

void TestCone( void ) {
	g_case = "cone";
	const OcclusionView_t view = LookAlongX();
	float window[ 4 ][ 3 ];
	OcclusionCone_t cone;
	Window( 1.0f, 1.0f, 0.75f, 0.75f, window );
	Require( BuildCone( view, MakeBox( 100.0f, 200.0f, 0.0f, 10.0f ), window, cone ) == OCC_CONE_EMPTY, "a box beside the window" );
	Require( BuildCone( view, MakeBox( -100.0f, 0.0f, 0.0f, 10.0f ), window, cone ) == OCC_CONE_EMPTY, "a box behind the eye" );
	Require( BuildCone( view, MakeBox( 5.0f, 0.0f, 0.0f, 10.0f ), window, cone ) == OCC_CONE_ENCLOSING, "a box around the eye" );

	// A narrow, off-centre window: what lies outside it does not have to be hidden.
	Window( 0.3f, -0.1f, 0.2f, 0.2f, window );
	OccluderMesh_t mesh;
	AddWall( mesh, 100.0f, 0.0f, 40.0f, -40.0f, 40.0f );
	mesh.Finish();
	OcclusionBox_t box = MakeBox( 200.0f, 40.0f, 0.0f, 60.0f );
	PadBox( view.eye, box );
	Require( BuildCone( view, box, window, cone ) == OCC_CONE_OK, "the box reaches the window" );
	OcclusionScratch_t scratch;
	int seed = -1;
	bool searched;
	Require( BoxHidden( mesh, view, box, cone, seed, true, g_allDrawn, scratch, searched ), "hidden within the window" );
	Require( !Hidden( mesh, view, MakeBox( 200.0f, 40.0f, 0.0f, 60.0f ) ), "seen outside it" );

	random_t rng = { 77u };
	for ( int i = 0; i < 20000; i++ ) {
		const float left = rng.Range( 0.2f, 1.5f );
		const float up = rng.Range( 0.2f, 1.2f );
		const float right = rng.Range( -0.1f, 1.5f );
		const float down = rng.Range( 0.1f, 1.2f );
		Window( left, right, down, up, window );
		OcclusionBox_t random = RandomBox( rng, -200.0f, 600.0f, 500.0f, 300.0f, 120.0f, 6.0f );
		if ( BuildCone( view, random, window, cone ) != OCC_CONE_OK ) {
			continue;
		}
		Require( cone.numCorners >= 3 && cone.numCorners <= OCC_MAX_CONE_CORNERS, "a cone has corners" );
		const float reference[ 3 ] = { static_cast<float>( cone.reference[ 0 ] ), static_cast<float>( cone.reference[ 1 ] ),
			static_cast<float>( cone.reference[ 2 ] ) };
		Require( ConeOutcode( cone, reference ) == 0, "the reference direction is inside" );
		for ( int k = 0; k < 8; k++ ) {
			const float p[ 3 ] = { rng.Range( -300.0f, 300.0f ), rng.Range( -300.0f, 300.0f ), rng.Range( -300.0f, 300.0f ) };
			Require( ConeOutcode( cone, p ) == ConeOutcodeScalar( cone, p ), "vector and scalar outcodes differ" );
		}
		// Every point of the box inside the window lies inside the cone.
		for ( int k = 0; k < 8; k++ ) {
			float p[ 3 ];
			for ( int c = 0; c < 3; c++ ) {
				p[ c ] = random.center[ c ] - view.eye[ c ];
			}
			for ( int a = 0; a < 3; a++ ) {
				const float t = rng.Range( -0.99f, 0.99f ) * random.extents[ a ];
				for ( int c = 0; c < 3; c++ ) {
					p[ c ] += random.axis[ a ][ c ] * t;
				}
			}
			bool inWindow = true;
			for ( int w = 0; w < 4; w++ ) {
				inWindow = inWindow && Dot3( window[ w ], p ) > 1.0e-3f;
			}
			Require( !inWindow || ConeOutcode( cone, p ) == 0, "a point of the box is outside its cone" );
			Require( Dot3( view.forward, p ) >= cone.minDepth - 0.01f, "a point of the box is nearer than its least depth" );
		}
	}
	g_passed++;
}

struct refTri_t {
	double	p[ 3 ][ 3 ];
	int		surface;
};

// Distance at which a ray first meets the front of a drawn triangle.
template<class drawnFn_t>
double TraceFront( const std::vector<refTri_t> &tris, const float *eye, const double *dir, double nearest, const drawnFn_t &drawn ) {
	double best = 1.0e30;
	for ( const refTri_t &tri : tris ) {
		double e1[ 3 ], e2[ 3 ], to[ 3 ];
		for ( int k = 0; k < 3; k++ ) {
			e1[ k ] = tri.p[ 1 ][ k ] - tri.p[ 0 ][ k ];
			e2[ k ] = tri.p[ 2 ][ k ] - tri.p[ 0 ][ k ];
			to[ k ] = eye[ k ] - tri.p[ 0 ][ k ];
		}
		const double px = dir[ 1 ] * e2[ 2 ] - dir[ 2 ] * e2[ 1 ];
		const double py = dir[ 2 ] * e2[ 0 ] - dir[ 0 ] * e2[ 2 ];
		const double pz = dir[ 0 ] * e2[ 1 ] - dir[ 1 ] * e2[ 0 ];
		const double det = e1[ 0 ] * px + e1[ 1 ] * py + e1[ 2 ] * pz;
		if ( det <= 1.0e-12 ) {
			continue;
		}
		const double u = ( to[ 0 ] * px + to[ 1 ] * py + to[ 2 ] * pz ) / det;
		if ( u < -1.0e-9 || u > 1.0 + 1.0e-9 ) {
			continue;
		}
		const double qx = to[ 1 ] * e1[ 2 ] - to[ 2 ] * e1[ 1 ];
		const double qy = to[ 2 ] * e1[ 0 ] - to[ 0 ] * e1[ 2 ];
		const double qz = to[ 0 ] * e1[ 1 ] - to[ 1 ] * e1[ 0 ];
		const double v = ( dir[ 0 ] * qx + dir[ 1 ] * qy + dir[ 2 ] * qz ) / det;
		if ( v < -1.0e-9 || u + v > 1.0 + 1.0e-9 ) {
			continue;
		}
		const double t = ( e2[ 0 ] * qx + e2[ 1 ] * qy + e2[ 2 ] * qz ) / det;
		if ( t >= nearest && t < best && drawn( tri.surface ) ) {
			best = t;
		}
	}
	return best;
}

struct scene_t {
	OccluderMesh_t			mesh;
	std::vector<refTri_t>	reference;

	void	Triangle( const vec_t &a, const vec_t &b, const vec_t &c, int surface ) {
		mesh.AddTriangle( a.v, b.v, c.v, surface );
		refTri_t tri;
		for ( int k = 0; k < 3; k++ ) {
			tri.p[ 0 ][ k ] = a.v[ k ];
			tri.p[ 1 ][ k ] = b.v[ k ];
			tri.p[ 2 ][ k ] = c.v[ k ];
		}
		tri.surface = surface;
		reference.push_back( tri );
	}
};

// Rough sheets across the view, joined within themselves and here and there to
// each other, with holes, folds that hang over, and blocks between them.
void BuildScene( random_t &rng, scene_t &scene ) {
	static const int N = 9;
	int surface = 0;
	const int sheets = 1 + static_cast<int>( rng.Range( 0.0f, 3.99f ) );
	vec_t grid[ 4 ][ N ][ N ];
	for ( int s = 0; s < sheets; s++ ) {
		const float depth = rng.Range( 60.0f, 260.0f );
		const float rough = rng.Range( 0.0f, 1.0f ) < 0.4f ? 0.0f : rng.Range( 0.0f, 45.0f );
		const float slide = rng.Range( 0.0f, 1.0f ) < 0.6f ? 0.0f : rng.Range( 0.0f, 60.0f );
		for ( int y = 0; y < N; y++ ) {
			for ( int z = 0; z < N; z++ ) {
				vec_t &p = grid[ s ][ y ][ z ];
				p.v[ 0 ] = depth + rng.Range( -rough, rough );
				p.v[ 1 ] = ( y - N / 2 ) * 80.0f + rng.Range( -slide, slide );
				p.v[ 2 ] = ( z - N / 2 ) * 60.0f + rng.Range( -slide, slide );
				if ( s > 0 && rng.Range( 0.0f, 1.0f ) < 0.15f ) {
					p = grid[ s - 1 ][ y ][ z ];
				}
			}
		}
		const float holes = rng.Range( 0.0f, 1.0f ) < 0.5f ? 0.0f : 0.06f;
		for ( int y = 0; y + 1 < N; y++ ) {
			for ( int z = 0; z + 1 < N; z++ ) {
				surface++;
				const vec_t &a = grid[ s ][ y ][ z ], &b = grid[ s ][ y ][ z + 1 ];
				const vec_t &c = grid[ s ][ y + 1 ][ z + 1 ], &d = grid[ s ][ y + 1 ][ z ];
				if ( rng.Range( 0.0f, 1.0f ) >= holes ) {
					scene.Triangle( a, b, c, surface );
				}
				if ( rng.Range( 0.0f, 1.0f ) >= holes ) {
					scene.Triangle( a, c, d, surface );
				}
			}
		}
	}
	const int blocks = static_cast<int>( rng.Range( 0.0f, 4.0f ) );
	for ( int i = 0; i < blocks; i++ ) {
		surface++;
		const float lo[ 3 ] = { rng.Range( 30.0f, 300.0f ), rng.Range( -150.0f, 100.0f ), rng.Range( -100.0f, 60.0f ) };
		vec_t p[ 8 ];
		for ( int c = 0; c < 8; c++ ) {
			for ( int k = 0; k < 3; k++ ) {
				p[ c ].v[ k ] = lo[ k ] + ( ( c & ( 1 << k ) ) ? rng.Range( 20.0f, 90.0f ) : 0.0f );
			}
		}
		static const int faces[ 6 ][ 4 ] = { { 0, 4, 6, 2 }, { 1, 3, 7, 5 }, { 0, 1, 5, 4 }, { 2, 6, 7, 3 }, { 0, 2, 3, 1 }, { 4, 5, 7, 6 } };
		for ( int f = 0; f < 6; f++ ) {
			scene.Triangle( p[ faces[ f ][ 0 ] ], p[ faces[ f ][ 1 ] ], p[ faces[ f ][ 2 ] ], surface );
			scene.Triangle( p[ faces[ f ][ 0 ] ], p[ faces[ f ][ 2 ] ], p[ faces[ f ][ 3 ] ], surface );
		}
	}
	scene.mesh.Finish();
}

// A surface with a polygon offset is drawn nearer than it is, through a wall
// that is just in front of it.
void TestPolygonOffset( void ) {
	g_case = "polygon offset";
	static const float nearPlane = 3.0f;
	static const float steps = 600.0f;
	const float shift = OffsetShift( steps, nearPlane );
	const auto drawnBefore = []( double surface, double wall ) {
		return nearPlane / surface + steps / 16777216.0 > nearPlane / wall;
	};

	static const float walls[] = { 200.0f, 700.0f, 2000.0f, 6000.0f };
	for ( float wall : walls ) {
		OccluderMesh_t mesh;
		AddWall( mesh, wall, -2.0f * wall, 2.0f * wall, -2.0f * wall, 2.0f * wall );
		mesh.Finish();
		int through = 0;
		for ( int i = 1; i <= 400; i++ ) {
			const float face = wall * ( 1.0f + i * 0.001f );
			const OcclusionBox_t box = MakeBox( face + 5.0f, 0.1f * wall, -0.2f * wall, 5.0f );
			OcclusionBox_t pulled = box;
			PullBox( LookAlongX().eye, shift, pulled );
			if ( drawnBefore( face, wall ) ) {
				through += Hidden( mesh, LookAlongX(), box ) ? 1 : 0;
				Require( !Hidden( mesh, LookAlongX(), pulled ), "a mark drawn before the wall is seen" );
			}
			if ( i == 400 ) {
				Require( Hidden( mesh, LookAlongX(), pulled ), "a mark far behind the wall is hidden" );
			}
		}
		Require( wall < 1000.0f || through > 0, "without the offset such a mark counts as hidden" );
	}

	random_t rng = { 0x2545F491u };
	for ( int i = 0; i < 20000; i++ ) {
		const OcclusionView_t view = LookAlongX( rng.Range( -50.0f, 50.0f ), rng.Range( -50.0f, 50.0f ) );
		const OcclusionBox_t box = RandomBox( rng, 100.0f, 5000.0f, 3000.0f, 2000.0f, 90.0f, 3.0f );
		OcclusionBox_t pulled = box;
		PullBox( view.eye, shift, pulled );
		for ( int corner = 0; corner < 8; corner++ ) {
			double from[ 3 ], to[ 3 ];
			for ( int k = 0; k < 3; k++ ) {
				from[ k ] = static_cast<double>( box.center[ k ] ) - view.eye[ k ];
				to[ k ] = static_cast<double>( pulled.center[ k ] ) - view.eye[ k ];
				for ( int a = 0; a < 3; a++ ) {
					const double side = ( corner & ( 1 << a ) ) ? 1.0 : -1.0;
					from[ k ] += side * box.axis[ a ][ k ] * box.extents[ a ];
					to[ k ] += side * pulled.axis[ a ][ k ] * pulled.extents[ a ];
				}
			}
			if ( from[ 0 ] < nearPlane ) {
				continue;		// clipped
			}
			const double scale = to[ 0 ] / from[ 0 ];
			Require( std::fabs( to[ 1 ] - from[ 1 ] * scale ) < 0.01 && std::fabs( to[ 2 ] - from[ 2 ] * scale ) < 0.01,
				"a pulled corner stays on its ray" );
			const double drawn = nearPlane / ( nearPlane / from[ 0 ] + steps / 16777216.0 );
			Require( to[ 0 ] <= drawn, "a corner is drawn no nearer than the pulled box" );
		}
	}
	g_passed++;
}

/*
	The answer "hidden" is checked with rays that know nothing of edges, cones or
	floods: each direction of the cone has to meet a drawn front face before the
	box.
*/
void TestAgainstRays( int scenes ) {
	g_case = "against rays";
	random_t rng = { 0x5EED1234u };
	OcclusionScratch_t scratch;
	int hiddenCount = 0, rayHidden = 0, asked = 0;
	uint64_t digest = 14695981039346656037ull;
	for ( int s = 0; s < scenes; s++ ) {
		scene_t scene;
		BuildScene( rng, scene );
		const int undrawn = rng.Range( 0.0f, 1.0f ) < 0.3f ? static_cast<int>( rng.Range( 1.0f, 60.0f ) ) : -1;
		const auto traced = [undrawn]( int surface ) { return surface != undrawn; };
		const auto drawn = [traced]( int surface, const float ( & )[ 3 ][ 3 ] ) { return traced( surface ); };
		for ( int q = 0; q < 40; q++ ) {
			const float eye[ 3 ] = { rng.Range( -80.0f, 60.0f ), rng.Range( -80.0f, 80.0f ), rng.Range( -60.0f, 60.0f ) };
			const OcclusionView_t view = LookAlongX( eye[ 0 ], eye[ 1 ], eye[ 2 ] );
			const OcclusionBox_t wanted = RandomBox( rng, 80.0f, 700.0f, 300.0f, 200.0f, 40.0f, 6.0f );
			OcclusionCone_t cone;
			cone.numCorners = 0;
			OcclusionBox_t box;
			const bool hidden = Hidden( scene.mesh, view, wanted, drawn, scratch, &cone, &box );
			if ( cone.numCorners == 0 ) {
				continue;
			}
			asked++;
			bool rays = true;
			for ( int r = 0; r < 24 && rays; r++ ) {
				double dir[ 3 ] = { 0.0, 0.0, 0.0 };
				for ( int c = 0; c < cone.numCorners; c++ ) {
					const float len = Length3( cone.corner[ c ] );
					// corners first, then points between them
					const double weight = r < cone.numCorners ? ( r == c ? 1.0 : 1.0e-4 ) : -std::log( rng.Range( 1.0e-6f, 1.0f ) );
					for ( int k = 0; k < 3; k++ ) {
						dir[ k ] += cone.corner[ c ][ k ] / len * weight;
					}
				}
				const double len = std::sqrt( dir[ 0 ] * dir[ 0 ] + dir[ 1 ] * dir[ 1 ] + dir[ 2 ] * dir[ 2 ] );
				double enter = 0.0, leave = 1.0e30;
				for ( int k = 0; k < 3; k++ ) {
					dir[ k ] /= len;
				}
				for ( int a = 0; a < 3; a++ ) {
					double o = 0.0, d = 0.0;
					for ( int k = 0; k < 3; k++ ) {
						o += ( static_cast<double>( view.eye[ k ] ) - box.center[ k ] ) * box.axis[ a ][ k ];
						d += dir[ k ] * box.axis[ a ][ k ];
					}
					if ( std::fabs( d ) < 1.0e-12 ) {
						continue;
					}
					const double t0 = ( -box.extents[ a ] - o ) / d;
					const double t1 = ( box.extents[ a ] - o ) / d;
					enter = std::max( enter, std::min( t0, t1 ) );
					leave = std::min( leave, std::max( t0, t1 ) );
				}
				if ( enter > leave ) {
					continue;	// rounding took the ray past a corner
				}
				const double hit = TraceFront( scene.reference, view.eye, dir, view.nearDepth, traced );
				rays = hit <= enter + 1.0e-3;
			}
			Require( !hidden || rays, "a box called hidden is seen" );
			hiddenCount += hidden ? 1 : 0;
			rayHidden += rays ? 1 : 0;
			digest = ( digest ^ ( hidden ? 3u : 1u ) ) * 1099511628211ull;
		}
	}
	// the same number for every compiler and instruction set
	std::printf( "  %d boxes, %d hidden by rays, %d proved hidden, verdicts %016llx\n", asked, rayHidden, hiddenCount,
		static_cast<unsigned long long>( digest ) );
	Require( hiddenCount > rayHidden / 4 && hiddenCount > scenes, "the proof hardly ever succeeds" );
	g_passed++;
}

void TestThreads( void ) {
	g_case = "threads";
	random_t rng = { 99u };
	scene_t scene;
	BuildScene( rng, scene );
	std::vector<OcclusionBox_t> boxes;
	for ( int i = 0; i < 400; i++ ) {
		boxes.push_back( RandomBox( rng, 80.0f, 700.0f, 300.0f, 200.0f, 40.0f, 0.0f ) );
	}
	std::vector<uint8_t> answers[ 4 ];
	std::vector<std::thread> threads;
	for ( int t = 0; t < 4; t++ ) {
		answers[ t ].resize( boxes.size() );
		threads.emplace_back( [&scene, &boxes, &answers, t]() {
			OcclusionScratch_t scratch;
			for ( size_t i = 0; i < boxes.size(); i++ ) {
				answers[ t ][ i ] = Hidden( scene.mesh, LookAlongX(), boxes[ i ], g_allDrawn, scratch ) ? 1 : 0;
			}
		} );
	}
	for ( std::thread &thread : threads ) {
		thread.join();
	}
	for ( int t = 1; t < 4; t++ ) {
		Require( answers[ t ] == answers[ 0 ], "threads disagree" );
	}
	g_passed++;
}

void TestSchedule( void ) {
	g_case = "schedule";
	OcclusionItem_t item;
	uint32_t frame = 0xFFFFFFF0u;	// across the wrap of the frame counter
	item.nextFrame = frame;
	uint32_t last = frame;
	int tests = 0;
	for ( int i = 0; i < 1000; i++, frame++ ) {
		if ( ItemIsDue( item, frame ) ) {
			Require( frame - last <= OCC_MAX_RETEST_FRAMES * 2, "a seen object is asked about again in time" );
			last = frame;
			tests++;
			ItemTested( item, frame, 37u, false );
			Require( !ItemIsDue( item, frame ), "it is not due twice in a frame" );
		}
	}
	Require( tests < 1000 / 14, "a seen object is asked about seldom" );
	ItemTested( item, frame, 37u, true );
	for ( int i = 0; i < 10; i++ ) {
		Require( ItemIsDue( item, frame + i ), "a hidden object is due in every frame" );
	}
	ItemTested( item, frame, 37u, false );
	Require( ItemIsDue( item, frame + 1 ), "an object that has just come out is asked about at once" );
	g_passed++;
}

void TestGovernor( void ) {
	g_case = "governor";
	// Never worth it: the stage is tried ever more seldom.
	OcclusionGovernor_t poor;
	int ran = 0;
	for ( int i = 0; i < 20000; i++ ) {
		const bool run = poor.ShouldRun();
		ran += run ? 1 : 0;
		poor.Frame( run ? 20.0f : 0.0f, run ? 5.0f : 0.0f );
	}
	Require( ran < 20000 / 25 && ran > 0, "a stage that does not pay rests, and is tried again" );

	// Clearly worth it: it never stops.
	OcclusionGovernor_t rich;
	for ( int i = 0; i < 5000; i++ ) {
		Require( rich.ShouldRun(), "a stage that pays runs" );
		rich.Frame( 20.0f, 60.0f );
	}

	// Between the two thresholds the state stays what it was.
	OcclusionGovernor_t started, stopped;
	for ( int i = 0; i < 200; i++ ) {
		started.Frame( 20.0f, 60.0f );
		stopped.Frame( stopped.ShouldRun() ? 20.0f : 0.0f, 0.0f );
	}
	Require( started.ShouldRun() && !stopped.ShouldRun(), "both states are reached" );
	for ( int i = 0; i < 4000; i++ ) {
		Require( started.State() == OcclusionGovernor_t::RUNNING, "a small profit keeps it running" );
		started.Frame( 20.0f, 24.0f );
		stopped.Frame( stopped.ShouldRun() ? 20.0f : 0.0f, stopped.ShouldRun() ? 24.0f : 0.0f );
		Require( stopped.State() != OcclusionGovernor_t::RUNNING, "a small profit does not start it" );
	}

	// One bad frame does not stop it, and equal histories agree.
	random_t rng = { 5u };
	OcclusionGovernor_t a, b;
	int changes = 0;
	for ( int i = 0; i < 20000; i++ ) {
		const float cost = i % 40 == 7 ? 300.0f : rng.Range( 5.0f, 15.0f );
		const float saving = rng.Range( 0.0f, 40.0f );
		const bool before = a.ShouldRun();
		a.Frame( before ? cost : 0.0f, before ? saving : 0.0f );
		b.Frame( before ? cost : 0.0f, before ? saving : 0.0f );
		Require( a.State() == b.State() && a.LastCost() == b.LastCost(), "one history leads to one decision" );
		changes += before != a.ShouldRun() ? 1 : 0;
	}
	Require( changes <= 2 * 20000 / OcclusionGovernor_t::FIRST_REST, "it does not flutter" );
	g_passed++;
}

} // namespace

int main( int argc, char **argv ) {
	const int scenes = argc > 1 ? std::atoi( argv[ 1 ] ) : 300;
	TestMeshLinks();
	TestOneWall();
	TestGaps();
	TestFolds();
	TestScissor();
	TestCone();
	TestPolygonOffset();
	TestAgainstRays( scenes );
	TestThreads();
	TestSchedule();
	TestGovernor();
	std::printf( "OcclusionCullingCoreTest: %d/11 passed\n", g_passed );
	return g_passed == 11 ? 0 : 1;
}
