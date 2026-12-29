/*
===========================================================================

openQ4 light-interaction geometry kernels shared by the serial and the
parallel renderer front end

Copyright (C) 2026 openQ4 contributors

This program is free software: you can redistribute it and/or modify it under
the terms of the GNU General Public License as published by the Free Software
Foundation, either version 3 of the License, or (at your option) any later
version.

===========================================================================
*/

#ifndef __INTERACTIONPREPCORE_H__
#define __INTERACTIONPREPCORE_H__

/*
===============================================================================

	The index lists of one surface under one light, from the per-triangle
	facing bytes and the per-vertex cull bits. Nothing here allocates, counts
	or touches shared state: the caller owns every array, so the main thread
	and a front-end worker run the same code on the same inputs.

	The selections are written without a branch per triangle. Which triangles
	of a character face a light is close to random to a branch predictor.

===============================================================================
*/

namespace openq4 {

// Copies the triangles of indexes that face the light (facing, NULL = all of
// them) and are not wholly behind one of its planes (cullBits, NULL = all are
// inside) and returns how many indexes were copied. dest holds numIndexes.
template< class index_t >
inline int InteractionGeo_SelectTriangles( index_t *dest, const index_t *indexes, const int numIndexes,
		const unsigned char *facing, const unsigned char *cullBits ) {
	int count = 0;
	if ( facing != nullptr && cullBits != nullptr ) {
		for ( int i = 0, face = 0; i + 2 < numIndexes; i += 3, ++face ) {
			const index_t i1 = indexes[i + 0];
			const index_t i2 = indexes[i + 1];
			const index_t i3 = indexes[i + 2];
			dest[count + 0] = i1;
			dest[count + 1] = i2;
			dest[count + 2] = i3;
			const int outside = cullBits[i1] & cullBits[i2] & cullBits[i3];
			count += 3 * ( int( facing[face] != 0 ) & int( outside == 0 ) );
		}
	} else if ( facing != nullptr ) {
		for ( int i = 0, face = 0; i + 2 < numIndexes; i += 3, ++face ) {
			dest[count + 0] = indexes[i + 0];
			dest[count + 1] = indexes[i + 1];
			dest[count + 2] = indexes[i + 2];
			count += 3 * int( facing[face] != 0 );
		}
	} else if ( cullBits != nullptr ) {
		for ( int i = 0; i + 2 < numIndexes; i += 3 ) {
			const index_t i1 = indexes[i + 0];
			const index_t i2 = indexes[i + 1];
			const index_t i3 = indexes[i + 2];
			dest[count + 0] = i1;
			dest[count + 1] = i2;
			dest[count + 2] = i3;
			count += 3 * int( ( cullBits[i1] & cullBits[i2] & cullBits[i3] ) == 0 );
		}
	} else {
		for ( int i = 0; i + 2 < numIndexes; i += 3 ) {
			dest[count + 0] = indexes[i + 0];
			dest[count + 1] = indexes[i + 1];
			dest[count + 2] = indexes[i + 2];
			count += 3;
		}
	}
	return count;
}

// The number of triangles that cast an infinite (turbo) shadow volume: those
// facing away from the light. With cullBits given, a triangle wholly behind
// one of the light's planes is marked as facing it, so that it casts nothing
// and closes its neighbours' silhouettes.
template< class index_t >
inline int InteractionGeo_MarkShadowFaces( unsigned char *facing, const index_t *indexes, const int numIndexes,
		const unsigned char *cullBits ) {
	const int numFaces = numIndexes / 3;
	int numShadowing = 0;
	if ( cullBits == nullptr ) {
		for ( int face = 0; face < numFaces; ++face ) {
			numShadowing += int( facing[face] == 0 );
		}
		return numShadowing;
	}
	for ( int face = 0, i = 0; face < numFaces; ++face, i += 3 ) {
		if ( facing[face] ) {
			continue;
		}
		if ( cullBits[indexes[i + 0]] & cullBits[indexes[i + 1]] & cullBits[indexes[i + 2]] ) {
			facing[face] = 1;
		} else {
			++numShadowing;
		}
	}
	return numShadowing;
}

// Side walls of an infinite shadow volume: two triangles for every edge whose
// faces disagree. Vertex v of the surface is the pair 2v (on the model) and
// 2v+1 (at infinity). facing carries one entry past the last face for dangling
// edges. dest holds 6 indexes for every edge; the number written is returned.
template< class index_t, class edge_t >
inline int InteractionGeo_EmitShadowSides( index_t *dest, const edge_t *edges, const int numEdges,
		const unsigned char *facing ) {
	index_t *out = dest;
	for ( int i = 0; i < numEdges; ++i ) {
		const int f1 = facing[edges[i].p1];
		const int f2 = facing[edges[i].p2];
		if ( !( f1 ^ f2 ) ) {
			continue;
		}
		const int v1 = int( edges[i].v1 ) << 1;
		const int v2 = int( edges[i].v2 ) << 1;

		// the winding of the two triangles follows from which face is lit
		out[0] = index_t( v1 );
		out[1] = index_t( v2 ^ f1 );
		out[2] = index_t( v2 ^ f2 );
		out[3] = index_t( v1 ^ f2 );
		out[4] = index_t( v1 ^ f1 );
		out[5] = index_t( v2 ^ 1 );
		out += 6;
	}
	return int( out - dest );
}

// Both caps: every shadowing face on the model and again on its projection.
// dest holds 6 indexes for every face InteractionGeo_MarkShadowFaces counted.
template< class index_t >
inline int InteractionGeo_EmitShadowCaps( index_t *dest, const index_t *indexes, const int numIndexes,
		const unsigned char *facing ) {
	index_t *out = dest;
	for ( int i = 0, face = 0; i + 2 < numIndexes; i += 3, ++face ) {
		if ( facing[face] ) {
			continue;
		}
		const int i0 = int( indexes[i + 0] ) << 1;
		const int i1 = int( indexes[i + 1] ) << 1;
		const int i2 = int( indexes[i + 2] ) << 1;
		out[0] = index_t( i2 );
		out[1] = index_t( i1 );
		out[2] = index_t( i0 );
		out[3] = index_t( i0 ^ 1 );
		out[4] = index_t( i1 ^ 1 );
		out[5] = index_t( i2 ^ 1 );
		out += 6;
	}
	return int( out - dest );
}

} // namespace openq4

#endif /* !__INTERACTIONPREPCORE_H__ */
