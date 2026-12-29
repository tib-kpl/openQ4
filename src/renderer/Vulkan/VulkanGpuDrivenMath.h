// Copyright (C) 2026 DarkMatter Productions
//

#ifndef __VULKAN_GPU_DRIVEN_MATH_H__
#define __VULKAN_GPU_DRIVEN_MATH_H__

/*
===============================================================================

	Maths and buffer layouts of the GPU-driven visibility passes, shared by the
	Vulkan and OpenGL back ends and mirrored by gpu_cull.comp, hiz_downsample.comp
	and their OpenGL counterparts.

	The depth pyramid ("Hi-Z") keeps, for blocks of 8x8 pixels and larger, the
	farthest depth inside the block. A bounding box whose nearest point lies
	behind that depth in every block it touches is hidden. All rounding goes
	towards larger rectangles and farther depths.

	- Level 0 has one texel per 8x8 pixels and is a whole number of 16x16 texel
	  groups wide and high, so each of the five levels halves exactly and one
	  dispatch builds them all.
	- Pixels outside the viewport count as the nearest depth: a query stays inside
	  the viewport, so they must not spoil the blocks along its edge.
	- Clip-space depth is [-1, 1] in OpenGL and with VK_EXT_depth_clip_control,
	  and [0, 1] otherwise.

===============================================================================
*/

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <math.h>

static constexpr uint32_t VK_GPU_DRIVEN_HIZ_BASE_SHIFT = 3u;		// a texel of level 0 covers 8x8 pixels
static constexpr uint32_t VK_GPU_DRIVEN_HIZ_LEVELS = 5u;			// blocks of 8, 16, 32, 64 and 128 pixels
static constexpr uint32_t VK_GPU_DRIVEN_HIZ_GROUP_TEXELS = 16u;		// level 0 texels per work group side
static constexpr int32_t VK_GPU_DRIVEN_HIZ_QUERY_TEXELS = 4;		// a query reads the finest level that it spans with this many texels
static constexpr int32_t VK_GPU_DRIVEN_HIZ_QUERY_LIMIT = 8;			// and gives up beyond this many on the last level
static constexpr uint32_t VK_GPU_DRIVEN_MAX_EYES = 2u;				// mono/left = 0, right = 1
static constexpr uint32_t VK_GPU_DRIVEN_MAX_CANDIDATES = 16384u;	// per view/slot
static constexpr uint32_t VK_GPU_DRIVEN_MAX_BATCHES = 128u;			// per dispatch
static constexpr uint32_t VK_GPU_DRIVEN_MAX_PASSES_PER_SLOT = 32u;	// depth + clustered + CSM/spot shadows + stereo
static constexpr uint32_t VK_GPU_DRIVEN_WORKGROUP_SIZE = 64u;

// Bits of the planes that VK_GpuDriven_ExtractFrustumPlanes writes.
static constexpr uint32_t VK_GPU_DRIVEN_NEAR_PLANE = 1u << 4;
static constexpr uint32_t VK_GPU_DRIVEN_ALL_PLANES = 0x3fu;

// Candidate flags
static constexpr uint32_t VK_GPU_DRIVEN_CAND_FLAG_ALLOW_HIZ = 1u << 0;
static constexpr uint32_t VK_GPU_DRIVEN_CAND_FLAG_ALLOW_FRUSTUM = 1u << 1;

// Cull dispatch mode (stored in hizParams[2])
static constexpr uint32_t VK_GPU_DRIVEN_MODE_PHASE1 = 0u;			// Frustum + prevHiZ -> outCmds + phase2Queue
static constexpr uint32_t VK_GPU_DRIVEN_MODE_PHASE2 = 1u;			// phase2Queue + currHiZ -> outCmds (disocclusion rescue)
static constexpr uint32_t VK_GPU_DRIVEN_MODE_SINGLE = 2u;			// Frustum + optional currHiZ -> outCmds (Clustered / Shadows)

// Cull view flags (stored in cullCounts[2])
static constexpr uint32_t VK_GPU_DRIVEN_VIEW_FLAG_CLIP_ZERO_TO_ONE = 1u << 0;
static constexpr uint32_t VK_GPU_DRIVEN_VIEW_FLAG_INDIRECT_COUNT = 1u << 1;	// 1 = compact via atomicAdd; 0 = in-place zero instanceCount
static constexpr uint32_t VK_GPU_DRIVEN_VIEW_FLAG_TWO_PHASE = 1u << 2;		// 1 = enqueue Phase-1 Hi-Z rejects for Phase 2
static constexpr uint32_t VK_GPU_DRIVEN_VIEW_FLAG_STATS_CLUSTERED = 1u << 3;

// GPU stats buffer indices (8 x uint32_t = 32 bytes)
static constexpr uint32_t VK_GPU_DRIVEN_STAT_FRUSTUM_CULLED = 0u;
static constexpr uint32_t VK_GPU_DRIVEN_STAT_PHASE1_PASSED = 1u;
static constexpr uint32_t VK_GPU_DRIVEN_STAT_PHASE1_HIZ_OCCLUDED = 2u;
static constexpr uint32_t VK_GPU_DRIVEN_STAT_PHASE2_RESCUED = 3u;
static constexpr uint32_t VK_GPU_DRIVEN_STAT_PHASE2_CONFIRMED = 4u;
static constexpr uint32_t VK_GPU_DRIVEN_STAT_TRIS_SUBMITTED = 5u;
static constexpr uint32_t VK_GPU_DRIVEN_STAT_TRIS_CULLED = 6u;
static constexpr uint32_t VK_GPU_DRIVEN_STAT_CLUSTERED_HIZ_CULLED = 7u;

// std430 / std140 GPU structures

struct vkGpuDrivenCullViewUniforms_t {
	float		currVP[ 16 ];
	float		prevVP[ 16 ];
	float		frustumPlanes[ 6 ][ 4 ];	// normalized: dot( p.xyz, pos ) + p.w >= 0 is inside
	float		viewportDims[ 4 ];			// [0]=vpW, [1]=vpH, others unused
	float		hizParams[ 4 ];				// [0]=unused, [1]=hasHiZ (0/1), [2]=mode (0/1/2), [3]=depthBias
	uint32_t	cullCounts[ 4 ];			// [0]=candidateCount, [1]=batchCount, [2]=viewFlags, [3]=reserved
};
static_assert( sizeof( vkGpuDrivenCullViewUniforms_t ) == 272, "vkGpuDrivenCullViewUniforms_t layout mismatch" );

struct vkGpuDrivenCandidate_t {
	float		boundsMin[ 4 ];				// xyz = world-space AABB min, w = uintBitsToFloat(drawDataIndex)
	float		boundsMax[ 4 ];				// xyz = world-space AABB max, w = uintBitsToFloat(batchIndex)
	uint32_t	indexCount;
	uint32_t	firstIndex;
	int32_t		vertexOffset;
	uint32_t	flags;						// VK_GPU_DRIVEN_CAND_FLAG_*
};
static_assert( sizeof( vkGpuDrivenCandidate_t ) == 48, "vkGpuDrivenCandidate_t layout mismatch" );

struct vkGpuDrivenBatchRange_t {
	uint32_t	outCmdOffset;				// start element index in outCmds[]
	uint32_t	maxCmds;					// maximum draws in this batch
	uint32_t	firstCandidate;				// start index in candidates[] (used for in-place fallback)
	uint32_t	reserved;
};
static_assert( sizeof( vkGpuDrivenBatchRange_t ) == 16, "vkGpuDrivenBatchRange_t layout mismatch" );

struct vkGpuDrivenIndirectCmd_t {
	uint32_t	indexCount;
	uint32_t	instanceCount;
	uint32_t	firstIndex;
	int32_t		vertexOffset;
	uint32_t	firstInstance;
};
static_assert( sizeof( vkGpuDrivenIndirectCmd_t ) == 20, "vkGpuDrivenIndirectCmd_t matches VkDrawIndexedIndirectCommand" );

struct vkGpuDrivenDepthDrawData_t {
	float		mvp[ 16 ];
	float		colorParams[ 4 ];			// rgb = fill color (0 for opaque), a = 1
};
static_assert( sizeof( vkGpuDrivenDepthDrawData_t ) == 80, "vkGpuDrivenDepthDrawData_t layout mismatch" );

struct vkGpuDrivenShadowDrawData_t {
	float		lightMvp[ 16 ];
	float		depthRow[ 4 ];				// model-local shadow depth plane (clip plane 2)
	float		biasParams[ 4 ];			// x = slopeScale, y = constOffset, z = 0, w = 0
};
static_assert( sizeof( vkGpuDrivenShadowDrawData_t ) == 96, "vkGpuDrivenShadowDrawData_t layout mismatch" );

struct vkGpuDrivenHiZPush_t {
	int32_t		viewWidth;
	int32_t		viewHeight;
	int32_t		viewX;						// of the viewport in the depth image
	int32_t		viewY;
	int32_t		flipY;						// the depth image stores its rows bottom up
};
static_assert( sizeof( vkGpuDrivenHiZPush_t ) == 20, "vkGpuDrivenHiZPush_t layout mismatch" );

struct vkGpuDrivenStatsGpu_t {
	uint32_t	counters[ 8 ];
};
static_assert( sizeof( vkGpuDrivenStatsGpu_t ) == 32, "vkGpuDrivenStatsGpu_t layout mismatch" );

struct vkGpuDrivenHiZLayout_t {
	uint32_t	width;						// of level 0, in texels
	uint32_t	height;
	uint32_t	groupsX;
	uint32_t	groupsY;
};

static inline bool VK_GpuDriven_HiZLayout( uint32_t vpWidth, uint32_t vpHeight, vkGpuDrivenHiZLayout_t &out ) {
	if ( vpWidth == 0u || vpHeight == 0u || vpWidth > 32768u || vpHeight > 32768u ) {
		return false;
	}
	const uint32_t groupPixels = VK_GPU_DRIVEN_HIZ_GROUP_TEXELS << VK_GPU_DRIVEN_HIZ_BASE_SHIFT;
	out.groupsX = ( vpWidth + groupPixels - 1u ) / groupPixels;
	out.groupsY = ( vpHeight + groupPixels - 1u ) / groupPixels;
	out.width = out.groupsX * VK_GPU_DRIVEN_HIZ_GROUP_TEXELS;
	out.height = out.groupsY * VK_GPU_DRIVEN_HIZ_GROUP_TEXELS;
	return true;
}

// What the depth pass of a view pays for a pyramid, with the cull dispatches and
// the interrupted render pass, and gets back for a triangle it need not draw. In
// nanoseconds of a GeForce RTX 4060 Laptop, by timestamp. Only their ratio
// matters: it decides when auto mode leaves the pyramid out.
static inline float VK_GpuDriven_HiZCost( uint32_t vpWidth, uint32_t vpHeight ) {
	return 35000.0f + 0.009f * static_cast<float>( vpWidth ) * static_cast<float>( vpHeight );
}

static inline float VK_GpuDriven_HiZSaving( uint32_t triangles ) {
	return 0.3f * static_cast<float>( triangles );
}

// Extract 6 inward-facing normalized frustum planes (dot(p.xyz, pos) + p.w >= 0 inside)
// from a column-major 4x4 View-Projection matrix (OpenGL [-1,1] or Vulkan [0,1] clip Z).
static inline void VK_GpuDriven_ExtractFrustumPlanes(
		const float vp[ 16 ], bool clipZeroToOne, float outPlanes[ 6 ][ 4 ] ) {
	// Rows of column-major matrix vp: row r = (vp[r], vp[4+r], vp[8+r], vp[12+r]).
	auto row = [&]( int r, int c ) -> float { return vp[ c * 4 + r ]; };

	// Left:   row3 + row0 >= 0
	// Right:  row3 - row0 >= 0
	// Bottom: row3 + row1 >= 0
	// Top:    row3 - row1 >= 0
	// Near:   clipZeroToOne ? row2 >= 0 : (row3 + row2) >= 0
	// Far:    row3 - row2 >= 0
	for ( int c = 0; c < 4; ++c ) {
		outPlanes[ 0 ][ c ] = row( 3, c ) + row( 0, c );
		outPlanes[ 1 ][ c ] = row( 3, c ) - row( 0, c );
		outPlanes[ 2 ][ c ] = row( 3, c ) + row( 1, c );
		outPlanes[ 3 ][ c ] = row( 3, c ) - row( 1, c );
		outPlanes[ 4 ][ c ] = clipZeroToOne ? row( 2, c ) : ( row( 3, c ) + row( 2, c ) );
		outPlanes[ 5 ][ c ] = row( 3, c ) - row( 2, c );
	}
	for ( int p = 0; p < 6; ++p ) {
		const float len = sqrtf(
				outPlanes[ p ][ 0 ] * outPlanes[ p ][ 0 ]
				+ outPlanes[ p ][ 1 ] * outPlanes[ p ][ 1 ]
				+ outPlanes[ p ][ 2 ] * outPlanes[ p ][ 2 ] );
		if ( len > 1.0e-7f ) {
			const float invLen = 1.0f / len;
			outPlanes[ p ][ 0 ] *= invLen;
			outPlanes[ p ][ 1 ] *= invLen;
			outPlanes[ p ][ 2 ] *= invLen;
			outPlanes[ p ][ 3 ] *= invLen;
		} else {
			// Degenerate plane (e.g. infinite far plane): make always-pass.
			outPlanes[ p ][ 0 ] = 0.0f;
			outPlanes[ p ][ 1 ] = 0.0f;
			outPlanes[ p ][ 2 ] = 0.0f;
			outPlanes[ p ][ 3 ] = 1.0f;
		}
	}
}

// Conservative AABB vs 6 inward-facing frustum planes test.
// Returns true if visible (intersects or inside frustum), false if strictly outside.
static inline bool VK_GpuDriven_FrustumIntersectsAABB(
		const float planes[ 6 ][ 4 ], const float bMin[ 3 ], const float bMax[ 3 ],
		uint32_t planeMask = VK_GPU_DRIVEN_ALL_PLANES ) {
	for ( int p = 0; p < 6; ++p ) {
		if ( ( planeMask & ( 1u << p ) ) == 0u ) {
			continue;
		}
		const float px = ( planes[ p ][ 0 ] >= 0.0f ) ? bMax[ 0 ] : bMin[ 0 ];
		const float py = ( planes[ p ][ 1 ] >= 0.0f ) ? bMax[ 1 ] : bMin[ 1 ];
		const float pz = ( planes[ p ][ 2 ] >= 0.0f ) ? bMax[ 2 ] : bMin[ 2 ];
		if ( planes[ p ][ 0 ] * px + planes[ p ][ 1 ] * py + planes[ p ][ 2 ] * pz + planes[ p ][ 3 ] < 0.0f ) {
			return false;
		}
	}
	return true;
}

// The texels of the pyramid that cover the pixels [px0..px1] x [py0..py1] of the
// viewport. False if the rectangle is too large to be worth reading.
struct vkGpuDrivenHiZQuery_t {
	int32_t		level;
	int32_t		tx0;
	int32_t		ty0;
	int32_t		tx1;
	int32_t		ty1;
};

static inline bool VK_GpuDriven_SelectHiZLevel(
		int32_t px0, int32_t py0, int32_t px1, int32_t py1, vkGpuDrivenHiZQuery_t &q ) {
	q.level = 0;
	q.tx0 = px0 >> VK_GPU_DRIVEN_HIZ_BASE_SHIFT;
	q.ty0 = py0 >> VK_GPU_DRIVEN_HIZ_BASE_SHIFT;
	q.tx1 = px1 >> VK_GPU_DRIVEN_HIZ_BASE_SHIFT;
	q.ty1 = py1 >> VK_GPU_DRIVEN_HIZ_BASE_SHIFT;
	while ( q.level + 1 < static_cast<int32_t>( VK_GPU_DRIVEN_HIZ_LEVELS )
			&& ( q.tx1 - q.tx0 >= VK_GPU_DRIVEN_HIZ_QUERY_TEXELS || q.ty1 - q.ty0 >= VK_GPU_DRIVEN_HIZ_QUERY_TEXELS ) ) {
		q.tx0 >>= 1;
		q.ty0 >>= 1;
		q.tx1 >>= 1;
		q.ty1 >>= 1;
		++q.level;
	}
	return q.tx1 - q.tx0 < VK_GPU_DRIVEN_HIZ_QUERY_LIMIT && q.ty1 - q.ty0 < VK_GPU_DRIVEN_HIZ_QUERY_LIMIT;
}

// Project a world-space AABB into the pixels [px0..px1] x [py0..py1] of the
// viewport, counted from its top left corner. Returns false for a box that
// crosses the near plane or lies off the screen: it counts as visible.
static inline bool VK_GpuDriven_ProjectAABBToHiZRect(
		const float vp[ 16 ], bool clipZeroToOne,
		const float bMin[ 3 ], const float bMax[ 3 ],
		int32_t vpW, int32_t vpH, float depthBias,
		int32_t &outPx0, int32_t &outPy0, int32_t &outPx1, int32_t &outPy1,
		float &outMinZ ) {
	if ( vpW <= 0 || vpH <= 0 ) {
		return false;
	}
	const float nearSafety = 1.0e-2f;
	float minX = 1.0e30f, maxX = -1.0e30f;
	float minY = 1.0e30f, maxY = -1.0e30f;
	float minZ = 1.0f;

	for ( int c = 0; c < 8; ++c ) {
		const float x = ( c & 1 ) ? bMax[ 0 ] : bMin[ 0 ];
		const float y = ( c & 2 ) ? bMax[ 1 ] : bMin[ 1 ];
		const float z = ( c & 4 ) ? bMax[ 2 ] : bMin[ 2 ];
		const float cx = vp[ 0 ] * x + vp[ 4 ] * y + vp[ 8 ] * z + vp[ 12 ];
		const float cy = vp[ 1 ] * x + vp[ 5 ] * y + vp[ 9 ] * z + vp[ 13 ];
		const float cz = vp[ 2 ] * x + vp[ 6 ] * y + vp[ 10 ] * z + vp[ 14 ];
		const float cw = vp[ 3 ] * x + vp[ 7 ] * y + vp[ 11 ] * z + vp[ 15 ];

		const float nearCheck = clipZeroToOne ? cz : ( cz + cw );
		if ( cw <= nearSafety || nearCheck <= nearSafety ) {
			return false;
		}
		const float invW = 1.0f / cw;
		const float ndcX = cx * invW;
		const float ndcY = cy * invW;
		const float ndcZ = cz * invW;
		const float sx = ( ndcX * 0.5f + 0.5f ) * static_cast<float>( vpW );
		const float sy = ( 0.5f - ndcY * 0.5f ) * static_cast<float>( vpH );
		const float sz = clipZeroToOne ? ndcZ : ( ndcZ * 0.5f + 0.5f );
		if ( sx < minX ) minX = sx;
		if ( sx > maxX ) maxX = sx;
		if ( sy < minY ) minY = sy;
		if ( sy > maxY ) maxY = sy;
		if ( sz < minZ ) minZ = sz;
	}

	// The pyramid knows nothing about a box that was off the screen.
	if ( maxX < 0.0f || minX >= static_cast<float>( vpW )
			|| maxY < 0.0f || minY >= static_cast<float>( vpH ) ) {
		return false;
	}

	int32_t px0 = static_cast<int32_t>( floorf( minX ) ) - 1;
	int32_t py0 = static_cast<int32_t>( floorf( minY ) ) - 1;
	int32_t px1 = static_cast<int32_t>( ceilf( maxX ) ) + 1;
	int32_t py1 = static_cast<int32_t>( ceilf( maxY ) ) + 1;
	if ( px0 < 0 ) px0 = 0;
	if ( py0 < 0 ) py0 = 0;
	if ( px1 >= vpW ) px1 = vpW - 1;
	if ( py1 >= vpH ) py1 = vpH - 1;
	if ( px0 > px1 || py0 > py1 ) {
		return false;
	}

	float zAdj = minZ - depthBias;
	if ( zAdj < 0.0f ) zAdj = 0.0f;
	if ( zAdj > 1.0f ) zAdj = 1.0f;

	outPx0 = px0;
	outPy0 = py0;
	outPx1 = px1;
	outPy1 = py1;
	outMinZ = zAdj;
	return true;
}

// World-space AABB of a transformed local AABB (column-major model matrix).
static inline void VK_GpuDriven_TransformBounds(
		const float modelMatrix[ 16 ],
		const float localMin[ 3 ], const float localMax[ 3 ],
		float outWorldMin[ 3 ], float outWorldMax[ 3 ] ) {
	for ( int row = 0; row < 3; ++row ) {
		float mn = modelMatrix[ 12 + row ];
		float mx = mn;
		for ( int col = 0; col < 3; ++col ) {
			const float m = modelMatrix[ col * 4 + row ];
			const float a = m * localMin[ col ];
			const float b = m * localMax[ col ];
			mn += ( a < b ) ? a : b;
			mx += ( a < b ) ? b : a;
		}
		outWorldMin[ row ] = mn;
		outWorldMax[ row ] = mx;
	}
}

#endif /* !__VULKAN_GPU_DRIVEN_MATH_H__ */
