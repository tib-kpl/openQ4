// Copyright (C) 2026 DarkMatter Productions
// Native test for the GPU-driven visibility maths that both back ends and their
// compute shaders share (VulkanGpuDrivenMath.h): the depth pyramid, frustum
// planes, bounds transform and the two-phase rescue. The software stage has its
// own test, OcclusionCullingCoreTest.cpp.

#include "../../../src/renderer/Vulkan/VulkanGpuDrivenMath.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {

int g_passed = 0;
const char *g_case = "init";

void Require( bool cond, const char *msg ) {
	if ( !cond ) {
		std::fprintf( stderr, "GpuDrivenVisibilityTest [%s]: %s\n", g_case, msg );
		std::exit( 1 );
	}
}

bool Near( float a, float b, float eps = 1.0e-4f ) {
	return std::fabs( a - b ) <= eps;
}

uint32_t NextRng( uint32_t &state ) {
	state ^= state << 13;
	state ^= state >> 17;
	state ^= state << 5;
	return state;
}

float RandRange( uint32_t &state, float lo, float hi ) {
	const float u = static_cast<float>( NextRng( state ) & 0x00FFFFFFu ) / static_cast<float>( 0x01000000u );
	return lo + ( hi - lo ) * u;
}

// Column-major OpenGL perspective matrix (right-handed, camera looks down -Z).
void BuildPerspectiveGL( float fovYRad, float aspect, float zNear, float zFar, float out[ 16 ] ) {
	std::memset( out, 0, sizeof( float ) * 16 );
	const float f = 1.0f / std::tan( fovYRad * 0.5f );
	out[ 0 ] = f / aspect;
	out[ 5 ] = f;
	out[ 10 ] = ( zFar + zNear ) / ( zNear - zFar );
	out[ 11 ] = -1.0f;
	out[ 14 ] = ( 2.0f * zFar * zNear ) / ( zNear - zFar );
}

// Asymmetric off-axis VR frustum projection (GL [-1, 1] clip Z).
void BuildFrustumGL( float l, float r, float b, float t, float n, float f, float out[ 16 ] ) {
	std::memset( out, 0, sizeof( float ) * 16 );
	out[ 0 ] = ( 2.0f * n ) / ( r - l );
	out[ 5 ] = ( 2.0f * n ) / ( t - b );
	out[ 8 ] = ( r + l ) / ( r - l );
	out[ 9 ] = ( t + b ) / ( t - b );
	out[ 10 ] = -( f + n ) / ( f - n );
	out[ 11 ] = -1.0f;
	out[ 14 ] = -( 2.0f * f * n ) / ( f - n );
}

void RemapGLToVulkanZeroToOne( const float glM[ 16 ], float vkM[ 16 ] ) {
	std::memcpy( vkM, glM, sizeof( float ) * 16 );
	for ( int col = 0; col < 4; ++col ) {
		vkM[ col * 4 + 2 ] = 0.5f * glM[ col * 4 + 2 ] + 0.5f * glM[ col * 4 + 3 ];
	}
}

void MultMat4( const float a[ 16 ], const float b[ 16 ], float out[ 16 ] ) {
	float tmp[ 16 ];
	for ( int col = 0; col < 4; ++col ) {
		for ( int row = 0; row < 4; ++row ) {
			float sum = 0.0f;
			for ( int k = 0; k < 4; ++k ) {
				sum += a[ k * 4 + row ] * b[ col * 4 + k ];
			}
			tmp[ col * 4 + row ] = sum;
		}
	}
	std::memcpy( out, tmp, sizeof( tmp ) );
}

void BuildCameraTranslateYaw( float camX, float camY, float camZ, float yawRad, float outView[ 16 ] ) {
	const float c = std::cos( -yawRad );
	const float s = std::sin( -yawRad );
	// R_y(-yaw) * T(-cam)
	float rot[ 16 ] = {
		 c, 0.0f, -s, 0.0f,
		0.0f, 1.0f, 0.0f, 0.0f,
		 s, 0.0f,  c, 0.0f,
		0.0f, 0.0f, 0.0f, 1.0f
	};
	float tr[ 16 ] = {
		1.0f, 0.0f, 0.0f, 0.0f,
		0.0f, 1.0f, 0.0f, 0.0f,
		0.0f, 0.0f, 1.0f, 0.0f,
		-camX, -camY, -camZ, 1.0f
	};
	MultMat4( rot, tr, outView );
}

void TestGpuDrivenABIs( void ) {
	g_case = "gpu_driven_abi";
	Require( sizeof( vkGpuDrivenCullViewUniforms_t ) == 272u, "CullViewUniforms size != 272" );
	Require( sizeof( vkGpuDrivenCandidate_t ) == 48u, "Candidate size != 48" );
	Require( sizeof( vkGpuDrivenBatchRange_t ) == 16u, "BatchRange size != 16" );
	Require( sizeof( vkGpuDrivenIndirectCmd_t ) == 20u, "IndirectCmd size != 20" );
	Require( sizeof( vkGpuDrivenDepthDrawData_t ) == 80u, "DepthDrawData size != 80" );
	Require( sizeof( vkGpuDrivenShadowDrawData_t ) == 96u, "ShadowDrawData size != 96" );
	Require( sizeof( vkGpuDrivenHiZPush_t ) == 20u, "HiZPush size != 20" );
	Require( sizeof( vkGpuDrivenStatsGpu_t ) == 32u, "StatsGpu size != 32" );
	Require( VK_GPU_DRIVEN_MAX_PASSES_PER_SLOT >= 32u, "Max passes per slot < 32" );
	++g_passed;
}

// A depth image with a viewport somewhere inside it.
struct DepthImage {
	int					width;
	int					height;
	int					viewX;
	int					viewY;			// of the first stored row that belongs to the viewport
	int					viewW;
	int					viewH;
	bool				bottomUp;
	std::vector<float>	depth;

	float &Stored( int x, int y ) { return depth[ static_cast<size_t>( y ) * width + x ]; }

	// By viewport pixel, counted from the top left corner as the queries count.
	float &Pixel( int x, int y ) {
		return Stored( viewX + x, viewY + ( bottomUp ? viewH - 1 - y : y ) );
	}

	// What textureGather returns the maximum of: the 2x2 texels around a corner.
	float Gather( int x, int y ) {
		float farthest = 0.0f;
		for ( int i = 0; i < 4; ++i ) {
			const int sx = std::max( 0, std::min( width - 1, x - 1 + ( i & 1 ) ) );
			const int sy = std::max( 0, std::min( height - 1, y - 1 + ( i >> 1 ) ) );
			farthest = std::max( farthest, Stored( sx, sy ) );
		}
		return farthest;
	}
};

struct Pyramid {
	vkGpuDrivenHiZLayout_t	size;
	std::vector<float>		levels[ VK_GPU_DRIVEN_HIZ_LEVELS ];

	float At( int level, int x, int y ) const {
		return levels[ level ][ static_cast<size_t>( y ) * ( size.width >> level ) + x ];
	}
};

// hiz_downsample.comp, one work group after the other.
Pyramid BuildPyramid( DepthImage &image ) {
	Pyramid pyr;
	Require( VK_GpuDriven_HiZLayout( image.viewW, image.viewH, pyr.size ), "a layout exists" );
	for ( uint32_t l = 0u; l < VK_GPU_DRIVEN_HIZ_LEVELS; ++l ) {
		pyr.levels[ l ].assign( static_cast<size_t>( pyr.size.width >> l ) * ( pyr.size.height >> l ), -1.0f );
	}
	for ( uint32_t gy = 0u; gy < pyr.size.groupsY; ++gy ) {
		for ( uint32_t gx = 0u; gx < pyr.size.groupsX; ++gx ) {
			float shared[ 16 ][ 16 ];
			for ( int ly = 0; ly < 16; ++ly ) {
				for ( int lx = 0; lx < 16; ++lx ) {
					const int tx = static_cast<int>( gx ) * 16 + lx;
					const int ty = static_cast<int>( gy ) * 16 + ly;
					float farthest = 0.0f;
					for ( int y = 0; y < 8; y += 2 ) {
						for ( int x = 0; x < 8; x += 2 ) {
							const int px = tx * 8 + x;
							int py = ty * 8 + y;
							if ( px >= image.viewW || py >= image.viewH ) {
								continue;
							}
							if ( image.bottomUp ) {
								py = image.viewH - 2 - py;
							}
							farthest = std::max( farthest, image.Gather( image.viewX + px + 1, image.viewY + py + 1 ) );
						}
					}
					shared[ ly ][ lx ] = farthest;
					pyr.levels[ 0 ][ static_cast<size_t>( ty ) * pyr.size.width + tx ] = farthest;
				}
			}
			for ( int l = 1, side = 8; side > 0; ++l, side >>= 1 ) {
				for ( int y = 0; y < side; ++y ) {
					for ( int x = 0; x < side; ++x ) {
						const float farthest = std::max(
								std::max( shared[ y * 2 ][ x * 2 ], shared[ y * 2 ][ x * 2 + 1 ] ),
								std::max( shared[ y * 2 + 1 ][ x * 2 ], shared[ y * 2 + 1 ][ x * 2 + 1 ] ) );
						shared[ y ][ x ] = farthest;
						pyr.levels[ l ][ ( static_cast<size_t>( gy ) * side + y ) * ( pyr.size.width >> l )
								+ static_cast<size_t>( gx ) * side + x ] = farthest;
					}
				}
			}
		}
	}
	return pyr;
}

DepthImage RandomImage( uint32_t &rng, int viewW, int viewH, int border, bool bottomUp ) {
	DepthImage image;
	image.viewW = viewW;
	image.viewH = viewH;
	image.viewX = border != 0 ? static_cast<int>( NextRng( rng ) % border ) : 0;
	image.viewY = border != 0 ? static_cast<int>( NextRng( rng ) % border ) : 0;
	image.width = image.viewX + viewW + ( border != 0 ? static_cast<int>( NextRng( rng ) % border ) : 0 );
	image.height = image.viewY + viewH + ( border != 0 ? static_cast<int>( NextRng( rng ) % border ) : 0 );
	image.bottomUp = bottomUp;
	image.depth.resize( static_cast<size_t>( image.width ) * image.height );
	for ( float &d : image.depth ) {
		const uint32_t r = NextRng( rng );
		d = ( r & 1023u ) == 0u ? 1.0f : 0.05f + 0.85f * static_cast<float>( ( r >> 10 ) & 65535u ) / 65535.0f;
	}
	return image;
}

bool HiddenByPyramid( const Pyramid &pyr, int px0, int py0, int px1, int py1, float minZ ) {
	vkGpuDrivenHiZQuery_t q;
	if ( !VK_GpuDriven_SelectHiZLevel( px0, py0, px1, py1, q ) ) {
		return false;
	}
	for ( int y = q.ty0; y <= q.ty1; ++y ) {
		for ( int x = q.tx0; x <= q.tx1; ++x ) {
			if ( minZ <= pyr.At( q.level, x, y ) ) {
				return false;
			}
		}
	}
	return true;
}

// Every texel holds at least the farthest depth of its block, and no more than
// the row or column of pixels next to an odd viewport can add.
void TestPyramidHoldsTheFarthestDepth( void ) {
	g_case = "pyramid";
	const int cases[][ 2 ] = {
		{ 1, 1 }, { 3, 5 }, { 8, 8 }, { 17, 13 }, { 127, 129 }, { 128, 128 }, { 131, 77 }, { 640, 360 }, { 1279, 719 }, { 1280, 720 }
	};
	uint32_t rng = 0x9E3779B9u;
	for ( const auto &dim : cases ) {
		for ( int variant = 0; variant < 4; ++variant ) {
			DepthImage image = RandomImage( rng, dim[ 0 ], dim[ 1 ], ( variant & 1 ) != 0 ? 40 : 0, ( variant & 2 ) != 0 );
			const Pyramid pyr = BuildPyramid( image );
			for ( uint32_t l = 0u; l < VK_GPU_DRIVEN_HIZ_LEVELS; ++l ) {
				const int block = 8 << l;
				for ( int ty = 0; ty < static_cast<int>( pyr.size.height >> l ); ++ty ) {
					for ( int tx = 0; tx < static_cast<int>( pyr.size.width >> l ); ++tx ) {
						float inside = 0.0f;
						float around = 0.0f;
						for ( int y = ty * block; y < std::min( image.viewH + 1, ( ty + 1 ) * block ); ++y ) {
							for ( int x = tx * block; x < std::min( image.viewW + 1, ( tx + 1 ) * block ); ++x ) {
								const int sx = image.viewX + x;
								const int sy = image.viewY + ( image.bottomUp ? image.viewH - 1 - y : y );
								if ( sx < image.width && sy >= 0 && sy < image.height ) {
									around = std::max( around, image.Stored( sx, sy ) );
								}
								if ( x < image.viewW && y < image.viewH ) {
									inside = std::max( inside, image.Pixel( x, y ) );
								}
							}
						}
						const float value = pyr.At( static_cast<int>( l ), tx, ty );
						Require( value >= inside, "a texel forgets a pixel of its block" );
						Require( value <= std::max( inside, around ), "a texel holds a depth from elsewhere" );
					}
				}
			}
		}
	}
	++g_passed;
}

// No rectangle is called hidden if one of its pixels is as far as the box.
void TestQueriesSeeEveryPixel( void ) {
	g_case = "queries";
	const int cases[][ 2 ] = {
		{ 1, 1 }, { 3, 5 }, { 131, 77 }, { 960, 540 }, { 1281, 721 }, { 2560, 1440 }
	};
	uint32_t rng = 0x13579BDFu;
	int hidden = 0;
	int refused = 0;
	for ( const auto &dim : cases ) {
		const int viewW = dim[ 0 ];
		const int viewH = dim[ 1 ];
		DepthImage image = RandomImage( rng, viewW, viewH, 0, false );
		std::fill( image.depth.begin(), image.depth.end(), 0.2f );
		const int holeX = static_cast<int>( NextRng( rng ) % viewW );
		const int holeY = static_cast<int>( NextRng( rng ) % viewH );
		image.Pixel( holeX, holeY ) = 1.0f;
		const Pyramid pyr = BuildPyramid( image );
		for ( int t = 0; t < 4000; ++t ) {
			int px0 = static_cast<int>( NextRng( rng ) % viewW );
			int py0 = static_cast<int>( NextRng( rng ) % viewH );
			const int spanX = 1 + static_cast<int>( NextRng( rng ) % ( ( t & 3 ) == 0 ? viewW : 40 ) );
			const int spanY = 1 + static_cast<int>( NextRng( rng ) % ( ( t & 3 ) == 0 ? viewH : 40 ) );
			const int px1 = std::min( viewW - 1, px0 + spanX );
			const int py1 = std::min( viewH - 1, py0 + spanY );
			vkGpuDrivenHiZQuery_t q;
			if ( !VK_GpuDriven_SelectHiZLevel( px0, py0, px1, py1, q ) ) {
				Require( px1 - px0 > 7 * 128 || py1 - py0 > 7 * 128, "only a large rectangle is refused" );
				refused++;
				continue;
			}
			const int shift = q.level + static_cast<int>( VK_GPU_DRIVEN_HIZ_BASE_SHIFT );
			Require( q.tx0 <= ( px0 >> shift ) && q.tx1 >= ( px1 >> shift )
					&& q.ty0 <= ( py0 >> shift ) && q.ty1 >= ( py1 >> shift ), "the texels cover the rectangle" );
			Require( q.tx0 >= 0 && q.tx1 < static_cast<int>( pyr.size.width >> q.level )
					&& q.ty0 >= 0 && q.ty1 < static_cast<int>( pyr.size.height >> q.level ), "the texels exist" );
			const bool containsHole = holeX >= px0 && holeX <= px1 && holeY >= py0 && holeY <= py1;
			const bool isHidden = HiddenByPyramid( pyr, px0, py0, px1, py1, 0.9f );
			Require( !( containsHole && isHidden ), "a pixel is overlooked" );
			hidden += isHidden ? 1 : 0;
		}
	}
	Require( hidden > 10000 && refused > 0, "the cases hide something and refuse something" );
	++g_passed;
}

void TestFrustumPlanesAndClipConventions( void ) {
	g_case = "frustum_planes_gl_and_vk";
	float projGL[ 16 ], projVK[ 16 ];
	// Off-axis VR-like asymmetric frustum to catch any symmetry bugs!
	BuildFrustumGL( -0.8f, 1.2f, -0.9f, 0.7f, 1.0f, 500.0f, projGL );
	RemapGLToVulkanZeroToOne( projGL, projVK );

	float planesGL[ 6 ][ 4 ], planesVK[ 6 ][ 4 ];
	VK_GpuDriven_ExtractFrustumPlanes( projGL, false, planesGL );
	VK_GpuDriven_ExtractFrustumPlanes( projVK, true, planesVK );

	// Both conventions must extract identical normalized planes!
	for ( int p = 0; p < 6; ++p ) {
		for ( int c = 0; c < 4; ++c ) {
			Require( Near( planesGL[ p ][ c ], planesVK[ p ][ c ], 1.0e-4f ),
					"GL vs Vulkan frustum plane mismatch" );
		}
	}

	// Box strictly inside frustum at z = -50.
	const float inMin[ 3 ] = { -5.0f, -5.0f, -55.0f };
	const float inMax[ 3 ] = { 5.0f, 5.0f, -45.0f };
	Require( VK_GpuDriven_FrustumIntersectsAABB( planesGL, inMin, inMax ), "inside box rejected" );
	Require( VK_GpuDriven_FrustumIntersectsAABB( planesVK, inMin, inMax ), "inside box rejected (VK)" );

	// Behind near plane (z in [-0.5, +5.0]).
	const float behindMin[ 3 ] = { -1.0f, -1.0f, -0.5f };
	const float behindMax[ 3 ] = { 1.0f, 1.0f, 5.0f };
	Require( !VK_GpuDriven_FrustumIntersectsAABB( planesGL, behindMin, behindMax ), "behind-near not culled" );
	Require( !VK_GpuDriven_FrustumIntersectsAABB( planesVK, behindMin, behindMax ), "behind-near not culled (VK)" );

	// A pass that clamps depth keeps what lies in front of its near plane.
	const uint32_t clampedPlanes = VK_GPU_DRIVEN_ALL_PLANES & ~VK_GPU_DRIVEN_NEAR_PLANE;
	const float beforeNearMin[ 3 ] = { -0.1f, -0.1f, -0.9f };
	const float beforeNearMax[ 3 ] = { 0.1f, 0.1f, -0.5f };
	Require( !VK_GpuDriven_FrustumIntersectsAABB( planesVK, beforeNearMin, beforeNearMax ), "before the near plane" );
	Require( VK_GpuDriven_FrustumIntersectsAABB( planesVK, beforeNearMin, beforeNearMax, clampedPlanes ), "kept with depth clamping" );
	Require( VK_GpuDriven_FrustumIntersectsAABB( planesGL, beforeNearMin, beforeNearMax, clampedPlanes ), "kept with depth clamping (GL)" );

	// Beyond far plane (z in [-600, -520]).
	const float farMin[ 3 ] = { -5.0f, -5.0f, -600.0f };
	const float farMax[ 3 ] = { 5.0f, 5.0f, -520.0f };
	Require( !VK_GpuDriven_FrustumIntersectsAABB( planesGL, farMin, farMax ), "beyond-far not culled" );
	Require( !VK_GpuDriven_FrustumIntersectsAABB( planesVK, farMin, farMax ), "beyond-far not culled (VK)" );

	// Straddling near plane (must be VISIBLE!).
	const float straddleMin[ 3 ] = { -1.0f, -1.0f, -2.0f };
	const float straddleMax[ 3 ] = { 1.0f, 1.0f, 2.0f };
	Require( VK_GpuDriven_FrustumIntersectsAABB( planesGL, straddleMin, straddleMax ), "near-straddling culled" );
	Require( VK_GpuDriven_FrustumIntersectsAABB( planesVK, straddleMin, straddleMax ), "near-straddling culled (VK)" );

	// Strictly outside right plane (x = +100 at z = -50 -> max visible x is 1.2 * 50 = 60).
	const float rightMin[ 3 ] = { 80.0f, -2.0f, -52.0f };
	const float rightMax[ 3 ] = { 90.0f, 2.0f, -48.0f };
	Require( !VK_GpuDriven_FrustumIntersectsAABB( planesGL, rightMin, rightMax ), "outside-right not culled" );
	++g_passed;
}

void TestArvoBoundsTransform( void ) {
	g_case = "arvo_bounds_transform";
	uint32_t rng = 0xCAFEBABEu;
	for ( int t = 0; t < 200; ++t ) {
		float m[ 16 ];
		for ( int i = 0; i < 16; ++i ) {
			m[ i ] = RandRange( rng, -5.0f, 5.0f );
		}
		m[ 3 ] = m[ 7 ] = m[ 11 ] = 0.0f;
		m[ 15 ] = 1.0f;
		float lMin[ 3 ], lMax[ 3 ];
		for ( int a = 0; a < 3; ++a ) {
			const float u = RandRange( rng, -50.0f, 50.0f );
			const float v = RandRange( rng, -50.0f, 50.0f );
			lMin[ a ] = std::min( u, v );
			lMax[ a ] = std::max( u, v );
		}
		float arvoMin[ 3 ], arvoMax[ 3 ];
		VK_GpuDriven_TransformBounds( m, lMin, lMax, arvoMin, arvoMax );

		float bruteMin[ 3 ] = { 1e30f, 1e30f, 1e30f };
		float bruteMax[ 3 ] = { -1e30f, -1e30f, -1e30f };
		for ( int c = 0; c < 8; ++c ) {
			const float x = ( c & 1 ) ? lMax[ 0 ] : lMin[ 0 ];
			const float y = ( c & 2 ) ? lMax[ 1 ] : lMin[ 1 ];
			const float z = ( c & 4 ) ? lMax[ 2 ] : lMin[ 2 ];
			for ( int r = 0; r < 3; ++r ) {
				const float w = m[ r ] * x + m[ 4 + r ] * y + m[ 8 + r ] * z + m[ 12 + r ];
				bruteMin[ r ] = std::min( bruteMin[ r ], w );
				bruteMax[ r ] = std::max( bruteMax[ r ], w );
			}
		}
		for ( int r = 0; r < 3; ++r ) {
			Require( Near( arvoMin[ r ], bruteMin[ r ], 1.0e-3f ), "Arvo min mismatch" );
			Require( Near( arvoMax[ r ], bruteMax[ r ], 1.0e-3f ), "Arvo max mismatch" );
		}
	}
	++g_passed;
}

void TestTwoPhaseDisocclusionRescue( void ) {
	g_case = "two_phase_disocclusion_rescue";
	// Simulate rapid sideways strafe past a corner wall:
	// Wall covers x in [-20, 0], y in [-20, 20], z = -20.
	// Target box B is at x in [-8, -4], y in [-2, 2], z in [-52, -48].
	// Frame N-1 camera at (0, 0, 0): wall completely covers B -> Phase 1 marks B occluded.
	// Frame N camera strafes hard to (+25, 0, 0): wall no longer covers B (depth at B's screen rect = 1.0)!
	// Phase 2 tests B against Frame N currHiZ with currVP -> MUST rescue B on Frame N!
	float proj[ 16 ];
	BuildPerspectiveGL( 1.2f, 16.0f / 9.0f, 1.0f, 1000.0f, proj );
	float projVK[ 16 ];
	RemapGLToVulkanZeroToOne( proj, projVK );

	float viewPrev[ 16 ], viewCurr[ 16 ], vpPrev[ 16 ], vpCurr[ 16 ];
	BuildCameraTranslateYaw( 0.0f, 0.0f, 0.0f, 0.0f, viewPrev );
	BuildCameraTranslateYaw( 25.0f, 0.0f, 0.0f, 0.0f, viewCurr );
	MultMat4( projVK, viewPrev, vpPrev );
	MultMat4( projVK, viewCurr, vpCurr );

	const float boxMin[ 3 ] = { -8.0f, -2.0f, -52.0f };
	const float boxMax[ 3 ] = { -4.0f,  2.0f, -48.0f };
	const int32_t vpW = 320, vpH = 180;

	// Compute wall depth at z = -20 in Vulkan [0,1].
	const float wallClipZ = projVK[ 10 ] * ( -20.0f ) + projVK[ 14 ];
	const float wallClipW = projVK[ 11 ] * ( -20.0f ) + projVK[ 15 ];
	const float wallDepth = wallClipZ / wallClipW;

	// Build Frame N-1 prevHiZ: left half of screen [0..vpW/2] covered by wallDepth; right half = 1.0.
	auto buildMaxHiZ = [&]( const std::vector<float> &fullZ ) {
		DepthImage image;
		image.width = image.viewW = vpW;
		image.height = image.viewH = vpH;
		image.viewX = image.viewY = 0;
		image.bottomUp = false;
		image.depth = fullZ;
		return BuildPyramid( image );
	};

	auto testOccluded = [&]( const float vp[ 16 ], const Pyramid &pyr ) -> bool {
		int32_t px0, py0, px1, py1;
		float minZ = 0.0f;
		if ( !VK_GpuDriven_ProjectAABBToHiZRect( vp, true, boxMin, boxMax, vpW, vpH, 0.0005f, px0, py0, px1, py1, minZ ) ) {
			return false;
		}
		return HiddenByPyramid( pyr, px0, py0, px1, py1, minZ );
	};

	// Frame N-1: wall occupies x in [-20, 0] -> entire left half of viewport (sx <= vpW/2) at wallDepth.
	std::vector<float> prevDepth( vpW * vpH, 1.0f );
	for ( int y = 0; y < vpH; ++y ) {
		for ( int x = 0; x <= vpW / 2; ++x ) {
			prevDepth[ y * vpW + x ] = wallDepth;
		}
	}
	const auto prevPyr = buildMaxHiZ( prevDepth );
	const bool phase1Occluded = testOccluded( vpPrev, prevPyr );
	Require( phase1Occluded, "Phase 1 should mark box behind Frame N-1 wall as occluded" );

	// Frame N: camera strafed to x = +25 so wall ends at world x = 0 (relative x = -25 at z = -20 -> off left edge!).
	// Box B is now in open space (depth = 1.0) -> Phase 2 MUST rescue B!
	std::vector<float> currDepth( vpW * vpH, 1.0f );
	const auto currPyr = buildMaxHiZ( currDepth );
	const bool phase2Occluded = testOccluded( vpCurr, currPyr );
	Require( !phase2Occluded, "Phase 2 FAILED to rescue disoccluded box — popping!" );

	// Box straddling near plane MUST return visible (ProjectAABBToHiZRect == false).
	const float nearMin[ 3 ] = { -2.0f, -2.0f, -3.0f };
	const float nearMax[ 3 ] = { 2.0f, 2.0f, 1.0f };
	int32_t px0, py0, px1, py1;
	float minZ = 0.0f;
	Require( !VK_GpuDriven_ProjectAABBToHiZRect( vpPrev, true, nearMin, nearMax, vpW, vpH, 0.0005f, px0, py0, px1, py1, minZ ),
			"near-straddling box must never be Hi-Z testable" );

	// Rapid 90-degree snap where box was off-screen in prevVP MUST return visible in Phase 1!
	float viewSnap[ 16 ], vpSnap[ 16 ];
	BuildCameraTranslateYaw( 0.0f, 0.0f, 0.0f, 1.5707963f, viewSnap );
	MultMat4( projVK, viewSnap, vpSnap );
	Require( !testOccluded( vpSnap, prevPyr ), "off-screen prevVP box must not be falsely occluded" );
	++g_passed;
}

} // namespace

int main( void ) {
	TestGpuDrivenABIs();
	TestPyramidHoldsTheFarthestDepth();
	TestQueriesSeeEveryPixel();
	TestFrustumPlanesAndClipConventions();
	TestArvoBoundsTransform();
	TestTwoPhaseDisocclusionRescue();
	std::printf( "GpuDrivenVisibilityTest: %d/%d passed\n", g_passed, g_passed );
	return 0;
}
