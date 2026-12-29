// Copyright (C) 2026 DarkMatter Productions
//

#ifndef __TRANSPARENCY_BATCH_CAPTURE_H__
#define __TRANSPARENCY_BATCH_CAPTURE_H__

/*
===============================================================================

	File layout of the primitive sets that "rendererTransparencyStatus capture"
	writes and tools/tests/native/TransparencyBatchBenchmark.cpp replays: one
	header, then primCount records in band order. Little-endian, no padding.

===============================================================================
*/

#include <cstdint>

namespace openq4 {
namespace transparency {

static constexpr char CAPTURE_MAGIC[8] = { 'O', 'Q', '4', 'T', 'B', 'Q', '1', '\n' };

struct CaptureHeader_t {
	char		magic[8];
	int32_t		primCount;
	int32_t		viewportWidth;
	int32_t		viewportHeight;
	float		worldView[16];
	float		worldViewProj[16];
};
static_assert( sizeof( CaptureHeader_t ) == 148, "capture header layout" );

struct CapturePrim_t {
	float		xyz[4][3];
	uint8_t		color[4][4];
	uint32_t	band;				// primitives of different bands are capped separately
	uint32_t	stateIndex;
	uint32_t	sourceSurfIndex;
	uint32_t	sourcePrimIndex;
	float		avgAlpha;
	uint8_t		stream;
	uint8_t		vertCount;
	uint8_t		fadeMode;
	uint8_t		pad;
};
static_assert( sizeof( CapturePrim_t ) == 88, "capture record layout" );

} // namespace transparency
} // namespace openq4

#endif /* !__TRANSPARENCY_BATCH_CAPTURE_H__ */
