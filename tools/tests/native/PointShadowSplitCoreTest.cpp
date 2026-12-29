// Copyright (C) 2026 DarkMatter Productions
//

#include "src/renderer/PointShadowSplitCore.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

static int g_failures = 0;

static void Expect( bool condition, const char *message ) {
	if ( !condition ) {
		std::fprintf( stderr, "FAIL: %s\n", message );
		++g_failures;
	}
}

static bool Near( float a, float b, float tolerance ) {
	return std::fabs( a - b ) <= tolerance;
}

static void TestMoversSize( void ) {
	Expect( PointShadowSplit_MoversSize( 512, 0 ) == 512, "step 0 keeps the static size" );
	Expect( PointShadowSplit_MoversSize( 512, 1 ) == 256, "step 1 halves the size" );
	Expect( PointShadowSplit_MoversSize( 512, 2 ) == 128, "step 2 quarters the size" );
	Expect( PointShadowSplit_MoversSize( 512, 9 ) == 128, "steps past two are clamped" );
	Expect( PointShadowSplit_MoversSize( 512, -3 ) == 512, "negative steps are clamped" );
	Expect( PointShadowSplit_MoversSize( 256, 2 ) == 128, "the smallest tier is the floor" );
	Expect( PointShadowSplit_MoversSize( 128, 2 ) == 128, "the smallest static cube has no lower tier" );
	Expect( PointShadowSplit_MoversSize( 2048, 2 ) == 512, "large cubes step down too" );
	Expect( PointShadowSplit_MoversSize( 0, 1 ) == 0, "no cube has no movers cube" );
}

static void TestReceiverScaling( void ) {
	const float scale = 0.75f;
	const pointShadowSplitReceiver_t same = PointShadowSplit_Receiver( scale, 512, 512 );
	Expect( !same.ownKernel, "equal cubes are combined lookup by lookup" );
	Expect( same.texelScale == 2.0f / 512.0f && same.texelBias == scale / 512.0f, "equal cubes use one texel and one bias" );
	const pointShadowSplitReceiver_t half = PointShadowSplit_Receiver( scale, 512, 256 );
	Expect( half.ownKernel, "a smaller movers cube is filtered by itself" );
	Expect( half.texelScale == same.texelScale * 2.0f, "the filter steps by the movers texel" );
	Expect( Near( half.texelBias, same.texelBias * 2.0f, 1.0e-9f ), "the bias grows with the movers texel" );
	const pointShadowSplitReceiver_t quarter = PointShadowSplit_Receiver( scale, 512, 128 );
	Expect( Near( quarter.texelBias, same.texelBias * 4.0f, 1.0e-9f ), "two tiers take four times the bias" );
	Expect( PointShadowSplit_FilterReach( 1.0f, 2.0f / 256.0f ) == 2.0f * PointShadowSplit_FilterReach( 1.0f, 2.0f / 512.0f ),
		"the filter's reach scales with the texel" );
	Expect( PointShadowSplit_FilterReach( std::numeric_limits<float>::quiet_NaN(), 0.01f ) == PointShadowSplit_FilterReach( 0.0f, 0.01f ),
		"an invalid radius counts as none" );
}

typedef float packedCones_t[4][POINT_SHADOW_SPLIT_CONES];

// the receiver shaders' test
static bool Inside( const packedCones_t packed, float x, float y, float z ) {
	const float length = std::sqrt( x * x + y * y + z * z );
	for ( int i = 0; i < POINT_SHADOW_SPLIT_CONES; ++i ) {
		if ( x * packed[0][i] + y * packed[1][i] + z * packed[2][i] >= length * packed[3][i] ) {
			return true;
		}
	}
	return false;
}

typedef struct {
	double	center[3];
	double	extent[3];
} box_t;

static box_t Cube( double x, double y, double z, double extent ) {
	const box_t box = { { x, y, z }, { extent, extent, extent } };
	return box;
}

static pointShadowCone_t ConeOf( const box_t &box ) {
	return PointShadowCone_FromBox( box.center, box.extent );
}

// Every point of the box must stay inside the cones.
static bool Covers( const packedCones_t packed, const box_t &box ) {
	const int STEPS = 12;
	for ( int axis = 0; axis < 3; ++axis ) {
		for ( int side = -1; side <= 1; side += 2 ) {
			for ( int i = 0; i <= STEPS; ++i ) {
				for ( int j = 0; j <= STEPS; ++j ) {
					double offset[3];
					offset[axis] = side;
					offset[( axis + 1 ) % 3] = 2.0 * i / STEPS - 1.0;
					offset[( axis + 2 ) % 3] = 2.0 * j / STEPS - 1.0;
					if ( !Inside( packed, static_cast<float>( box.center[0] + offset[0] * box.extent[0] ),
							static_cast<float>( box.center[1] + offset[1] * box.extent[1] ),
							static_cast<float>( box.center[2] + offset[2] * box.extent[2] ) ) ) {
						return false;
					}
				}
			}
		}
	}
	return true;
}

// the light inside the box: every direction
static bool CoversEverything( const packedCones_t packed ) {
	return Covers( packed, Cube( 0.0, 0.0, 0.0, 1.0 ) );
}

static void TestFilterKernel( void ) {
	Expect( PointShadowSplit_FilterKernel( 0, 9, 1.0f ) == POINT_SHADOW_KERNEL_GRID, "the default filter is the grid" );
	Expect( PointShadowSplit_FilterKernel( 0, 6, 1.0f ) == POINT_SHADOW_KERNEL_GRID, "six taps round up to the grid" );
	Expect( PointShadowSplit_FilterKernel( 0, 9, 1.5f ) == 9, "another radius takes nine separate taps" );
	Expect( PointShadowSplit_FilterKernel( 1, 9, 1.0f ) == 9, "a rotated filter takes nine separate taps" );
	Expect( PointShadowSplit_FilterKernel( 0, 5, 1.0f ) == 5 && PointShadowSplit_FilterKernel( 1, 2, 1.0f ) == 5,
		"two to five taps are the ring" );
	Expect( PointShadowSplit_FilterKernel( 0, 13, 1.0f ) == 13 && PointShadowSplit_FilterKernel( 1, 10, 1.0f ) == 13,
		"ten taps and more are thirteen" );
	Expect( PointShadowSplit_FilterKernel( 2, 13, 1.0f ) == POINT_SHADOW_KERNEL_VOGEL
		&& PointShadowSplit_FilterKernel( 2, 2, 2.0f ) == POINT_SHADOW_KERNEL_VOGEL, "mode two is the Vogel disk" );
	for ( int mode = 0; mode <= 2; ++mode ) {
		Expect( PointShadowSplit_FilterKernel( mode, 1, 1.0f ) == POINT_SHADOW_KERNEL_SINGLE, "one tap is one comparison" );
		Expect( PointShadowSplit_FilterKernel( mode, 13, 0.0f ) == POINT_SHADOW_KERNEL_SINGLE, "no radius is one comparison" );
	}
}

static void TestConeMerge( void ) {
	// a cube's near corners are the farthest from its axis
	const pointShadowCone_t wide = ConeOf( Cube( 100.0, 0.0, 0.0, 30.0 ) );
	const pointShadowCone_t narrow = ConeOf( Cube( 100.0, 0.0, 0.0, 3.0 ) );
	const pointShadowCone_t side = ConeOf( Cube( 0.0, 100.0, 0.0, 30.0 ) );
	const float angle = std::atan2( 30.0f * 1.4142136f, 70.0f );
	Expect( Near( wide.halfAngle, angle, 1.0e-5f ) && wide.axis[0] == 1.0f, "a box spans the angle to its corners" );
	Expect( PointShadowCone_Merge( wide, narrow ).halfAngle == wide.halfAngle
		&& PointShadowCone_Merge( narrow, wide ).halfAngle == wide.halfAngle, "a cone inside another adds nothing" );
	const pointShadowCone_t merged = PointShadowCone_Merge( wide, side );
	Expect( Near( merged.halfAngle, 0.7853982f + angle, 1.0e-5f ), "a merge reaches both far edges and no further" );
	Expect( Near( merged.axis[0], 0.7071068f, 1.0e-5f ) && Near( merged.axis[1], 0.7071068f, 1.0e-5f ), "its axis lies between" );
	Expect( PointShadowCone_IsFull( PointShadowCone_Merge( narrow, ConeOf( Cube( -100.0, 0.0, 0.0, 3.0 ) ) ) ),
		"opposite cones have no cone between them" );
	Expect( Near( static_cast<float>( PointShadowCone_Share( wide ) ), 0.5f - 0.5f * std::cos( angle ), 1.0e-6f )
		&& PointShadowCone_Share( PointShadowCone_Full() ) == 1.0, "a cone's share of all directions" );
	Expect( PointShadowCone_MergeGrowth( wide, narrow ) <= 0.0 && PointShadowCone_MergeGrowth( narrow, side ) > 0.0,
		"only a merge that costs no receiver is free" );
}

static void TestCones( void ) {
	pointShadowCones_t cones;
	packedCones_t packed;
	PointShadowCones_Clear( cones );
	PointShadowCones_Pack( cones, 0.1f, packed );
	Expect( !Inside( packed, 1.0f, 0.0f, 0.0f ) && !Inside( packed, 0.0f, -1.0f, 0.0f ), "no caster passes nothing" );

	const box_t first = Cube( 100.0, 0.0, 0.0, 14.0 );
	PointShadowCones_Add( cones, ConeOf( first ) );
	PointShadowCones_Pack( cones, 0.0f, packed );
	Expect( cones.count == 1 && Covers( packed, first ), "one caster is covered" );
	Expect( !Inside( packed, 0.0f, 1.0f, 0.0f ) && !Inside( packed, -1.0f, 0.0f, 0.0f ), "one small caster leaves most directions out" );
	Expect( !Inside( packed, 100.0f, 24.0f, 0.0f ), "a direction just past the caster is out" );
	PointShadowCones_Pack( cones, 0.1f, packed );
	Expect( Inside( packed, 100.0f, 24.0f, 0.0f ), "the filter's reach brings it in" );

	// casters apart keep the directions between them out
	const box_t behind = Cube( -100.0, 0.0, 0.0, 14.0 );
	PointShadowCones_Add( cones, ConeOf( behind ) );
	PointShadowCones_Pack( cones, 0.0f, packed );
	Expect( cones.count == 2 && Covers( packed, first ) && Covers( packed, behind ), "opposite casters are both covered" );
	Expect( !Inside( packed, 0.0f, 1.0f, 0.0f ) && !Inside( packed, 0.0f, 0.0f, -1.0f ), "nothing between opposite casters is" );
	PointShadowCones_Add( cones, ConeOf( Cube( 200.0, 2.0, 1.0, 1.0 ) ) );
	Expect( cones.count == 2, "a caster behind another takes no cone of its own" );

	// a set of casters in every arrangement the merge distinguishes
	const int COUNT = 9;
	const box_t boxes[COUNT] = {
		Cube( 100.0, 0.0, 0.0, 4.0 ), { { 90.0, 60.0, 10.0 }, { 2.0, 12.0, 6.0 } }, { { 50.0, -80.0, 30.0 }, { 20.0, 4.0, 18.0 } },
		Cube( 100.0, 0.001, 0.0, 25.0 ), Cube( 200.0, 2.0, 1.0, 1.0 ), Cube( 20.0, 90.0, -70.0, 5.0 ),
		{ { -10.0, 100.0, 40.0 }, { 0.0, 3.0, 3.0 } }, Cube( -100.0, 0.0, 0.0, 2.0 ), { { 0.0, 0.0, 90.0 }, { 4.0, 1.0, 0.0 } }
	};
	bool covered = true;
	bool bounded = true;
	bool open = true;
	for ( int step = 1; step < COUNT; ++step ) {
		if ( step % 3 == 0 ) {
			continue;	// would not visit every caster
		}
		for ( int start = 0; start < COUNT; ++start ) {
			PointShadowCones_Clear( cones );
			for ( int i = 0; i < COUNT; ++i ) {
				PointShadowCones_Add( cones, ConeOf( boxes[( start + i * step ) % COUNT] ) );
				PointShadowCones_Pack( cones, 0.0f, packed );
				bounded &= cones.count >= 1 && cones.count <= POINT_SHADOW_SPLIT_CONES;
				for ( int j = 0; j <= i; ++j ) {
					covered &= Covers( packed, boxes[( start + j * step ) % COUNT] );
				}
			}
			open &= !Inside( packed, -50.0f, -50.0f, -50.0f );
		}
	}
	Expect( covered, "every caster stays covered in any order" );
	Expect( bounded, "never more cones than a receiver tests" );
	Expect( open, "a side with no caster stays out" );

	PointShadowCones_Clear( cones );
	PointShadowCones_Add( cones, ConeOf( behind ) );
	PointShadowCones_Add( cones, ConeOf( Cube( 100.0, 0.0, 0.0, 101.0 ) ) );
	PointShadowCones_Pack( cones, 0.0f, packed );
	Expect( cones.count == 1 && CoversEverything( packed ), "a caster around the light covers every direction" );
	PointShadowCones_Add( cones, ConeOf( first ) );
	Expect( cones.count == 1 && PointShadowCone_IsFull( cones.cone[0] ), "and stays so" );

	// a long wall beside the light: its bounding sphere would hold the light
	const box_t wall = { { 0.0, 60.0, 0.0 }, { 200.0, 4.0, 60.0 } };
	PointShadowCones_Clear( cones );
	PointShadowCones_Add( cones, ConeOf( wall ) );
	PointShadowCones_Pack( cones, 0.0f, packed );
	Expect( Covers( packed, wall ) && !Inside( packed, 0.0f, -1.0f, 0.0f ), "a wall beside the light leaves the other side out" );

	const double invalid = std::numeric_limits<double>::quiet_NaN();
	const double unbounded = std::numeric_limits<double>::infinity();
	Expect( PointShadowCone_IsFull( ConeOf( Cube( invalid, 0.0, 0.0, 1.0 ) ) )
		&& PointShadowCone_IsFull( ConeOf( Cube( 100.0, 0.0, 0.0, invalid ) ) )
		&& PointShadowCone_IsFull( ConeOf( Cube( 100.0, 0.0, 0.0, unbounded ) ) )
		&& PointShadowCone_IsFull( ConeOf( Cube( 0.0, 0.0, 0.0, 1.0 ) ) ), "a caster nothing can be said of covers every direction" );

	// a reach past half a turn must not wrap around
	PointShadowCones_Clear( cones );
	PointShadowCones_Add( cones, ConeOf( wall ) );
	PointShadowCones_Pack( cones, 3.0f, packed );
	Expect( CoversEverything( packed ), "a wide reach passes every direction" );
}

static void TestFaceKeys( void ) {
	pointShadowFaceKeys_t resident;
	pointShadowFaceKeys_t wanted;
	std::memset( &resident, 0, sizeof( resident ) );

	// a wall on +X, a beam across +X and +Y, a crate on -Z
	PointShadowFaceKeys_Add( resident, 0, 0x1234u );
	PointShadowFaceKeys_Add( resident, 0, 0x9999u );
	PointShadowFaceKeys_Add( resident, 2, 0x9999u );
	PointShadowFaceKeys_Add( resident, 5, 0x77u );

	std::memset( &wanted, 0, sizeof( wanted ) );
	PointShadowFaceKeys_Add( wanted, 5, 0x77u );
	PointShadowFaceKeys_Add( wanted, 2, 0x9999u );
	PointShadowFaceKeys_Add( wanted, 0, 0x9999u );
	PointShadowFaceKeys_Add( wanted, 0, 0x1234u );
	Expect( PointShadowFaceKeys_DirtyMask( true, resident, wanted ) == 0, "the order casters arrive in is not part of a face" );
	Expect( PointShadowFaceKeys_DirtyMask( false, resident, wanted ) == POINT_SHADOW_ALL_FACES, "an unusable cube keeps no face" );

	// the spanning beam changes: both faces it reaches, no other
	std::memset( &wanted, 0, sizeof( wanted ) );
	PointShadowFaceKeys_Add( wanted, 0, 0x1234u );
	PointShadowFaceKeys_Add( wanted, 0, 0x9998u );
	PointShadowFaceKeys_Add( wanted, 2, 0x9998u );
	PointShadowFaceKeys_Add( wanted, 5, 0x77u );
	Expect( PointShadowFaceKeys_DirtyMask( true, resident, wanted ) == ( ( 1 << 0 ) | ( 1 << 2 ) ), "a caster over two faces dirties both" );

	// the crate crosses from -Z to -Y: the face it left and the one it entered
	wanted = resident;
	wanted.sum[5] = 0;
	wanted.count[5] = 0;
	PointShadowFaceKeys_Add( wanted, 3, 0x78u );
	Expect( PointShadowFaceKeys_DirtyMask( true, resident, wanted ) == ( ( 1 << 5 ) | ( 1 << 3 ) ), "a caster that crosses dirties the face it left" );

	// the crate is removed
	wanted = resident;
	wanted.sum[5] = 0;
	wanted.count[5] = 0;
	Expect( PointShadowFaceKeys_DirtyMask( true, resident, wanted ) == ( 1 << 5 ), "a removed caster dirties the face it was on" );

	// a caster whose hash happens to be zero is still counted
	wanted = resident;
	PointShadowFaceKeys_Add( wanted, 4, 0u );
	Expect( PointShadowFaceKeys_DirtyMask( true, resident, wanted ) == ( 1 << 4 ), "the caster count is part of a face" );

	pointShadowFaceKeys_t local;
	pointShadowFaceKeys_t global;
	pointShadowFaceKeys_t both;
	std::memset( &local, 0, sizeof( local ) );
	std::memset( &global, 0, sizeof( global ) );
	PointShadowFaceKeys_Add( global, 1, 5u );
	PointShadowFaceKeys_Add( local, 1, 7u );
	PointShadowFaceKeys_Combine( global, local, both );
	Expect( both.sum[1] == 12u && both.count[1] == 2, "the GLOBAL map holds both ownerships" );
	PointShadowFaceKeys_Combine( both, local, both );
	Expect( both.count[1] == 3, "a set can be combined in place" );

	// a light's two sets, one caster in each
	const pointShadowFaceKeys_t light[2] = { global, local };
	Expect( PointShadowFaceKeys_ForMap( light, 2, 2, false, both ) && both.sum[1] == 5u && both.count[1] == 1,
		"the LOCAL map leaves the second set out" );
	Expect( PointShadowFaceKeys_ForMap( light, 2, 2, true, both ) && both.sum[1] == 12u && both.count[1] == 2,
		"the GLOBAL map takes both sets" );
	// The option turned on behind the front end: the light has casters and no
	// set names them. Compared, the empty faces would all count as current.
	const pointShadowFaceKeys_t unrecorded[2] = {};
	pointShadowFaceKeys_t held;
	const bool named = PointShadowFaceKeys_ForMap( unrecorded, 0, 2, true, held );
	Expect( !named && PointShadowFaceKeys_DirtyMask( true, held, unrecorded[0] ) == 0
		&& PointShadowFaceKeys_DirtyMask( named, held, unrecorded[0] ) == POINT_SHADOW_ALL_FACES,
		"casters that were not recorded leave no face usable" );
	Expect( PointShadowFaceKeys_ForMap( unrecorded, 0, 0, true, held ), "a light with no static caster has nothing to name" );
	Expect( !PointShadowFaceKeys_ForMap( light, 1, 2, false, both ), "one caster missing is enough, whichever map it is in" );
	Expect( PointShadowFaceMask_Count( POINT_SHADOW_ALL_FACES ) == 6 && PointShadowFaceMask_Count( 0x21 ) == 2 && PointShadowFaceMask_Count( 0 ) == 0,
		"faces are counted from the mask" );
}

static void TestReasonNames( void ) {
	for ( int i = 0; i < POINT_SHADOW_SPLIT_REASON_COUNT; ++i ) {
		Expect( std::strcmp( PointShadowSplit_ReasonName( i ), "unknown" ) != 0, "every reason has a name" );
		for ( int j = 0; j < i; ++j ) {
			Expect( std::strcmp( PointShadowSplit_ReasonName( i ), PointShadowSplit_ReasonName( j ) ) != 0, "reason names differ" );
		}
	}
	Expect( std::strcmp( PointShadowSplit_ReasonName( POINT_SHADOW_SPLIT_REASON_COUNT ), "unknown" ) == 0, "a value past the end has no name" );
}

int main( void ) {
	TestMoversSize();
	TestReceiverScaling();
	TestFilterKernel();
	TestConeMerge();
	TestCones();
	TestFaceKeys();
	TestReasonNames();
	if ( g_failures != 0 ) {
		std::fprintf( stderr, "%d point shadow split check(s) failed\n", g_failures );
		return 1;
	}
	std::printf( "Point shadow split core: ok\n" );
	return 0;
}
