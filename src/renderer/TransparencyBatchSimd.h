// Copyright (C) 2026 DarkMatter Productions
//

#ifndef __TRANSPARENCY_BATCH_SIMD_H__
#define __TRANSPARENCY_BATCH_SIMD_H__

/*
===============================================================================

	Vector types for the transparency batching core (REN-29).

	Every variant performs the same IEEE single-precision operations in the
	same order, so the scalar, SSE2, NEON and AVX2 paths produce bit-identical
	results. Three rules keep it that way:
	- Min and Max are (a < b) ? a : b and (a > b) ? a : b, which is what minps
	  and maxps do. NEON's own min/max differ for signed zeros.
	- Nothing here fuses a multiply with an add. The build already compiles
	  with -ffp-contract=off.
	- Horizontal sums are left to the caller, who adds the lanes in order.

===============================================================================
*/

#include <cstdint>
#include <cstring>

#if ( defined( _M_X64 ) && !defined( _M_ARM64EC ) ) || defined( __x86_64__ )
#define OPENQ4_TB_SSE2 1
#define OPENQ4_TB_AVX2 1
#include <immintrin.h>
#if defined( _MSC_VER )
#include <intrin.h>
#endif
#elif defined( __SSE2__ ) || ( defined( _M_IX86_FP ) && _M_IX86_FP >= 2 )
#define OPENQ4_TB_SSE2 1
#include <emmintrin.h>
#elif defined( __aarch64__ ) || defined( _M_ARM64 )
#define OPENQ4_TB_NEON 1
#include <arm_neon.h>
#endif

#if defined( OPENQ4_TB_AVX2 )
#if defined( _MSC_VER ) && !defined( __clang__ )
#define OPENQ4_TB_AVX2_TARGET
#else
#define OPENQ4_TB_AVX2_TARGET __attribute__(( target( "avx2" ) ))
#endif
#endif

namespace openq4 {
namespace transparency {

enum SimdLevel_t : int {
	SIMD_LEVEL_AUTO = 0,	// the best level this processor supports
	SIMD_LEVEL_SCALAR,
	SIMD_LEVEL_VECTOR4,		// SSE2 on x86, NEON on ARM64
	SIMD_LEVEL_AVX2
};

namespace detail {

#if defined( OPENQ4_TB_AVX2 )
#if defined( _MSC_VER ) && defined( __clang__ )
__attribute__(( target( "xsave" ) ))
#endif
static inline bool DetectAvx2() {
#if defined( _MSC_VER )
	int regs[4];
	__cpuid( regs, 0 );
	if ( regs[0] < 7 ) {
		return false;
	}
	__cpuid( regs, 1 );
	const int osxsaveAndAvx = ( 1 << 27 ) | ( 1 << 28 );
	if ( ( regs[2] & osxsaveAndAvx ) != osxsaveAndAvx ) {
		return false;
	}
	if ( ( _xgetbv( 0 ) & 6 ) != 6 ) {
		return false;	// the OS does not save the upper register halves
	}
	__cpuidex( regs, 7, 0 );
	return ( regs[1] & ( 1 << 5 ) ) != 0;
#else
	return __builtin_cpu_supports( "avx2" ) != 0;
#endif
}
#endif

// Resolves a requested level to one this processor and build can run.
static inline SimdLevel_t ResolveSimdLevel( SimdLevel_t requested ) {
	if ( requested == SIMD_LEVEL_SCALAR ) {
		return SIMD_LEVEL_SCALAR;
	}
#if defined( OPENQ4_TB_AVX2 )
	static const bool hasAvx2 = DetectAvx2();
	if ( hasAvx2 && requested != SIMD_LEVEL_VECTOR4 ) {
		return SIMD_LEVEL_AVX2;
	}
#endif
#if defined( OPENQ4_TB_SSE2 ) || defined( OPENQ4_TB_NEON )
	return SIMD_LEVEL_VECTOR4;
#else
	return SIMD_LEVEL_SCALAR;
#endif
}

static inline const char *SimdLevelName( SimdLevel_t level ) {
	switch ( ResolveSimdLevel( level ) ) {
		case SIMD_LEVEL_AVX2:
			return "avx2";
		case SIMD_LEVEL_VECTOR4:
#if defined( OPENQ4_TB_NEON )
			return "neon";
#else
			return "sse2";
#endif
		default:
			return "scalar";
	}
}

/*
===============================================================================

	ScalarVec4: four lanes of plain float arithmetic. The fallback for other
	processors, and what the vector types are checked against.

===============================================================================
*/
struct ScalarVec4 {
	struct F { float v[4]; };
	struct M { bool v[4]; };

	static inline F Load( const float *p ) { F r; std::memcpy( r.v, p, sizeof( r.v ) ); return r; }
	static inline void Store( float *p, const F &a ) { std::memcpy( p, a.v, sizeof( a.v ) ); }
	static inline F Set( float s ) { return F{ { s, s, s, s } }; }

	static inline F Add( const F &a, const F &b ) { F r; for ( int i = 0; i < 4; ++i ) r.v[i] = a.v[i] + b.v[i]; return r; }
	static inline F Sub( const F &a, const F &b ) { F r; for ( int i = 0; i < 4; ++i ) r.v[i] = a.v[i] - b.v[i]; return r; }
	static inline F Mul( const F &a, const F &b ) { F r; for ( int i = 0; i < 4; ++i ) r.v[i] = a.v[i] * b.v[i]; return r; }
	static inline F Div( const F &a, const F &b ) { F r; for ( int i = 0; i < 4; ++i ) r.v[i] = a.v[i] / b.v[i]; return r; }
	static inline F Min( const F &a, const F &b ) { F r; for ( int i = 0; i < 4; ++i ) r.v[i] = ( a.v[i] < b.v[i] ) ? a.v[i] : b.v[i]; return r; }
	static inline F Max( const F &a, const F &b ) { F r; for ( int i = 0; i < 4; ++i ) r.v[i] = ( a.v[i] > b.v[i] ) ? a.v[i] : b.v[i]; return r; }
	static inline F Neg( const F &a ) { F r; for ( int i = 0; i < 4; ++i ) r.v[i] = -a.v[i]; return r; }

	static inline M Less( const F &a, const F &b ) { M r; for ( int i = 0; i < 4; ++i ) r.v[i] = a.v[i] < b.v[i]; return r; }
	static inline M LessEqual( const F &a, const F &b ) { M r; for ( int i = 0; i < 4; ++i ) r.v[i] = a.v[i] <= b.v[i]; return r; }
	static inline M Equal( const F &a, const F &b ) { M r; for ( int i = 0; i < 4; ++i ) r.v[i] = a.v[i] == b.v[i]; return r; }
	static inline M And( const M &a, const M &b ) { M r; for ( int i = 0; i < 4; ++i ) r.v[i] = a.v[i] && b.v[i]; return r; }
	static inline M Or( const M &a, const M &b ) { M r; for ( int i = 0; i < 4; ++i ) r.v[i] = a.v[i] || b.v[i]; return r; }
	static inline unsigned int Bits( const M &m ) {
		return ( m.v[0] ? 1u : 0u ) | ( m.v[1] ? 2u : 0u ) | ( m.v[2] ? 4u : 0u ) | ( m.v[3] ? 8u : 0u );
	}
	static inline F Select( const M &m, const F &a, const F &b ) { F r; for ( int i = 0; i < 4; ++i ) r.v[i] = m.v[i] ? a.v[i] : b.v[i]; return r; }

	static inline M FromBits( unsigned int bits ) { M r; for ( int i = 0; i < 4; ++i ) r.v[i] = ( ( bits >> i ) & 1u ) != 0u; return r; }
	static inline F RoundToZero( const F &a ) { F r; for ( int i = 0; i < 4; ++i ) r.v[i] = static_cast<float>( static_cast<int32_t>( a.v[i] ) ); return r; }

	// ( a1, a2, a3, a0 ): the next corner of each corner
	static inline F Next( const F &a ) { return F{ { a.v[1], a.v[2], a.v[3], a.v[0] } }; }
	template <int LANE> static inline F Splat( const F &a ) { return Set( a.v[LANE] ); }

	// Corner rows ( x, y, z, unused ) to one vector per axis.
	static inline void TransposeXYZ( const float p[4][4], F &x, F &y, F &z ) {
		for ( int i = 0; i < 4; ++i ) {
			x.v[i] = p[i][0];
			y.v[i] = p[i][1];
			z.v[i] = p[i][2];
		}
	}
	// ( min x, min y, max x, max y )
	static inline F Bounds( const F &x, const F &y ) {
		auto lo = []( float a, float b ) { return ( a < b ) ? a : b; };
		auto hi = []( float a, float b ) { return ( a > b ) ? a : b; };
		return F{ {
			lo( lo( x.v[0], x.v[2] ), lo( x.v[1], x.v[3] ) ),
			lo( lo( y.v[0], y.v[2] ), lo( y.v[1], y.v[3] ) ),
			hi( hi( x.v[0], x.v[2] ), hi( x.v[1], x.v[3] ) ),
			hi( hi( y.v[0], y.v[2] ), hi( y.v[1], y.v[3] ) )
		} };
	}
	// Truncates each lane into out and returns a bit per lane that had a fraction.
	static inline unsigned int Truncate( const F &a, int32_t out[4] ) {
		unsigned int bits = 0u;
		for ( int i = 0; i < 4; ++i ) {
			out[i] = static_cast<int32_t>( a.v[i] );
			bits |= ( static_cast<float>( out[i] ) < a.v[i] ) ? ( 1u << i ) : 0u;
		}
		return bits;
	}
};

#if defined( OPENQ4_TB_SSE2 )
/*
===============================================================================

	SSE2

===============================================================================
*/
struct Sse2Vec4 {
	typedef __m128 F;
	typedef __m128 M;

	static inline F Load( const float *p ) { return _mm_loadu_ps( p ); }
	static inline void Store( float *p, F a ) { _mm_storeu_ps( p, a ); }
	static inline F Set( float s ) { return _mm_set1_ps( s ); }

	static inline F Add( F a, F b ) { return _mm_add_ps( a, b ); }
	static inline F Sub( F a, F b ) { return _mm_sub_ps( a, b ); }
	static inline F Mul( F a, F b ) { return _mm_mul_ps( a, b ); }
	static inline F Div( F a, F b ) { return _mm_div_ps( a, b ); }
	static inline F Min( F a, F b ) { return _mm_min_ps( a, b ); }
	static inline F Max( F a, F b ) { return _mm_max_ps( a, b ); }
	static inline F Neg( F a ) { return _mm_xor_ps( a, _mm_set1_ps( -0.0f ) ); }

	static inline M Less( F a, F b ) { return _mm_cmplt_ps( a, b ); }
	static inline M LessEqual( F a, F b ) { return _mm_cmple_ps( a, b ); }
	static inline M Equal( F a, F b ) { return _mm_cmpeq_ps( a, b ); }
	static inline M And( M a, M b ) { return _mm_and_ps( a, b ); }
	static inline M Or( M a, M b ) { return _mm_or_ps( a, b ); }
	static inline unsigned int Bits( M m ) { return static_cast<unsigned int>( _mm_movemask_ps( m ) ); }
	static inline F Select( M m, F a, F b ) { return _mm_or_ps( _mm_and_ps( m, a ), _mm_andnot_ps( m, b ) ); }

	static inline M FromBits( unsigned int bits ) {
		const __m128i lanes = _mm_set_epi32( 8, 4, 2, 1 );
		return _mm_castsi128_ps( _mm_cmpeq_epi32( _mm_and_si128( _mm_set1_epi32( static_cast<int>( bits ) ), lanes ), lanes ) );
	}
	static inline F RoundToZero( F a ) { return _mm_cvtepi32_ps( _mm_cvttps_epi32( a ) ); }

	static inline F Next( F a ) { return _mm_shuffle_ps( a, a, _MM_SHUFFLE( 0, 3, 2, 1 ) ); }
	template <int LANE> static inline F Splat( F a ) { return _mm_shuffle_ps( a, a, _MM_SHUFFLE( LANE, LANE, LANE, LANE ) ); }

	static inline void TransposeXYZ( const float p[4][4], F &x, F &y, F &z ) {
		const __m128 r0 = _mm_loadu_ps( p[0] );
		const __m128 r1 = _mm_loadu_ps( p[1] );
		const __m128 r2 = _mm_loadu_ps( p[2] );
		const __m128 r3 = _mm_loadu_ps( p[3] );
		const __m128 xy01 = _mm_unpacklo_ps( r0, r1 );	// x0 x1 y0 y1
		const __m128 xy23 = _mm_unpacklo_ps( r2, r3 );
		const __m128 zw01 = _mm_unpackhi_ps( r0, r1 );
		const __m128 zw23 = _mm_unpackhi_ps( r2, r3 );
		x = _mm_movelh_ps( xy01, xy23 );
		y = _mm_movehl_ps( xy23, xy01 );
		z = _mm_movelh_ps( zw01, zw23 );
	}
	static inline F Bounds( F x, F y ) {
		const __m128 lo = _mm_unpacklo_ps( x, y );		// x0 y0 x1 y1
		const __m128 hi = _mm_unpackhi_ps( x, y );		// x2 y2 x3 y3
		const __m128 mn = _mm_min_ps( lo, hi );
		const __m128 mx = _mm_max_ps( lo, hi );
		const __m128 mn2 = _mm_min_ps( mn, _mm_movehl_ps( mn, mn ) );
		const __m128 mx2 = _mm_max_ps( mx, _mm_movehl_ps( mx, mx ) );
		return _mm_movelh_ps( mn2, mx2 );
	}
	static inline unsigned int Truncate( F a, int32_t out[4] ) {
		const __m128i i = _mm_cvttps_epi32( a );
		_mm_storeu_si128( reinterpret_cast<__m128i *>( out ), i );
		return static_cast<unsigned int>( _mm_movemask_ps( _mm_cmplt_ps( _mm_cvtepi32_ps( i ), a ) ) );
	}
};
typedef Sse2Vec4 NativeVec4;

#elif defined( OPENQ4_TB_NEON )
/*
===============================================================================

	NEON (ARM64)

===============================================================================
*/
struct NeonVec4 {
	typedef float32x4_t F;
	typedef uint32x4_t M;

	static inline F Load( const float *p ) { return vld1q_f32( p ); }
	static inline void Store( float *p, F a ) { vst1q_f32( p, a ); }
	static inline F Set( float s ) { return vdupq_n_f32( s ); }

	static inline F Add( F a, F b ) { return vaddq_f32( a, b ); }
	static inline F Sub( F a, F b ) { return vsubq_f32( a, b ); }
	static inline F Mul( F a, F b ) { return vmulq_f32( a, b ); }
	static inline F Div( F a, F b ) { return vdivq_f32( a, b ); }
	static inline F Min( F a, F b ) { return vbslq_f32( vcltq_f32( a, b ), a, b ); }
	static inline F Max( F a, F b ) { return vbslq_f32( vcgtq_f32( a, b ), a, b ); }
	static inline F Neg( F a ) { return vnegq_f32( a ); }

	static inline M Less( F a, F b ) { return vcltq_f32( a, b ); }
	static inline M LessEqual( F a, F b ) { return vcleq_f32( a, b ); }
	static inline M Equal( F a, F b ) { return vceqq_f32( a, b ); }
	static inline M And( M a, M b ) { return vandq_u32( a, b ); }
	static inline M Or( M a, M b ) { return vorrq_u32( a, b ); }
	static inline unsigned int Bits( M m ) {
		static const uint32_t laneBits[4] = { 1u, 2u, 4u, 8u };
		return vaddvq_u32( vandq_u32( m, vld1q_u32( laneBits ) ) );
	}
	static inline F Select( M m, F a, F b ) { return vbslq_f32( m, a, b ); }

	static inline M FromBits( unsigned int bits ) {
		static const uint32_t laneBits[4] = { 1u, 2u, 4u, 8u };
		return vtstq_u32( vdupq_n_u32( bits ), vld1q_u32( laneBits ) );
	}
	static inline F RoundToZero( F a ) { return vcvtq_f32_s32( vcvtq_s32_f32( a ) ); }

	static inline F Next( F a ) { return vextq_f32( a, a, 1 ); }
	template <int LANE> static inline F Splat( F a ) { return vdupq_n_f32( vgetq_lane_f32( a, LANE ) ); }

	static inline void TransposeXYZ( const float p[4][4], F &x, F &y, F &z ) {
		const float32x4x4_t r = vld4q_f32( &p[0][0] );
		x = r.val[0];
		y = r.val[1];
		z = r.val[2];
	}
	static inline F Bounds( F x, F y ) {
		const F lo = vzip1q_f32( x, y );
		const F hi = vzip2q_f32( x, y );
		const F mn = Min( lo, hi );
		const F mx = Max( lo, hi );
		const F mn2 = Min( mn, vcombine_f32( vget_high_f32( mn ), vget_high_f32( mn ) ) );
		const F mx2 = Max( mx, vcombine_f32( vget_high_f32( mx ), vget_high_f32( mx ) ) );
		return vcombine_f32( vget_low_f32( mn2 ), vget_low_f32( mx2 ) );
	}
	static inline unsigned int Truncate( F a, int32_t out[4] ) {
		const int32x4_t i = vcvtq_s32_f32( a );
		vst1q_s32( out, i );
		return Bits( vcltq_f32( vcvtq_f32_s32( i ), a ) );
	}
};
typedef NeonVec4 NativeVec4;

#else
typedef ScalarVec4 NativeVec4;
#endif

} // namespace detail
} // namespace transparency
} // namespace openq4

#endif /* !__TRANSPARENCY_BATCH_SIMD_H__ */
