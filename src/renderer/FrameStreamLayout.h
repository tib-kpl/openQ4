/*
===========================================================================

openQ4 layout of vertex streams that workers write in one block (REN-31)

Copyright (C) 2026 openQ4 contributors

This program is free software: you can redistribute it and/or modify it under
the terms of the GNU General Public License as published by the Free Software
Foundation, either version 3 of the License, or (at your option) any later
version.

===========================================================================
*/

#ifndef __FRAME_STREAM_LAYOUT_H__
#define __FRAME_STREAM_LAYOUT_H__

namespace openq4 {

// Every stream starts on its own 16 bytes, as the vertex cache aligns the
// streams it hands out one by one.
const int FRAME_STREAM_ALIGNMENT = 16;

// Gives a stream of that many bytes its place behind the used bytes of a block
// and returns the offset, or -1 with used unchanged when it does not fit into
// the limit or is no stream at all.
inline int FrameStream_Place( int &used, const int bytes, const int limit ) {
	if ( bytes <= 0 || used < 0 ) {
		return -1;
	}
	const long long start = ( static_cast<long long>( used ) + FRAME_STREAM_ALIGNMENT - 1 )
		/ FRAME_STREAM_ALIGNMENT * FRAME_STREAM_ALIGNMENT;
	if ( start + bytes > limit ) {
		return -1;
	}
	used = static_cast<int>( start + bytes );
	return static_cast<int>( start );
}

}	// namespace openq4

#endif /* !__FRAME_STREAM_LAYOUT_H__ */
