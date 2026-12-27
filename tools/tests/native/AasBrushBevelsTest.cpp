// Stand-ins for the winding and plane operations used by the production method.
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

struct idVec3 {
	float x, y, z;
	float &operator[]( int i ) { return i == 0 ? x : i == 1 ? y : z; }
	float operator[]( int i ) const { return i == 0 ? x : i == 1 ? y : z; }
	idVec3 operator-( idVec3 v ) const { return {x-v.x, y-v.y, z-v.z}; }
	float Dot( idVec3 v ) const { return x*v.x + y*v.y + z*v.z; }
	idVec3 Cross( idVec3 v ) const { return {y*v.z-z*v.y, z*v.x-x*v.z, x*v.y-y*v.x}; }
	float Normalize() {
		float length = std::sqrt( Dot( *this ) );
		if ( length ) { x /= length; y /= length; z /= length; }
		return length;
	}
	idVec3 ToVec3() const { return *this; }
};
const idVec3 vec3_origin = {};
enum { PLANETYPE_TRUEAXIAL = 6 };
struct idPlane {
	idVec3 n;
	float d;
	idVec3 Normal() const { return n; }
	int Type() const {
		return ( ( n.x != 0 ) + ( n.y != 0 ) + ( n.z != 0 ) == 1 ) ? 0 : PLANETYPE_TRUEAXIAL;
	}
	void SetNormal( idVec3 v ) { n = v; }
	void SetDist( float dist ) { d = dist; }
	void FitThroughPoint( idVec3 p ) { d = n.Dot( p ); }
	float Distance( idVec3 p ) const { return n.Dot( p ) - d; }
	bool Compare( idPlane p, float angle, float distance ) const {
		for ( int i = 0; i < 3; ++i ) {
			if ( std::fabs( n[i] - p.n[i] ) > angle ) return false;
		}
		return std::fabs( d - p.d ) <= distance;
	}
};
struct idWinding : std::vector<idVec3> {
	int GetNumPoints() const { return int( size() ); }
};
enum { SFL_BEVEL = 2 };
struct idBrushSide {
	idPlane plane;
	idWinding *winding = nullptr;
	idBrushSide( idPlane p, int ) : plane( p ) {}
	~idBrushSide() { delete winding; }
	void SetFlag( int ) {}
};
struct idBrush {
	struct : std::vector<idBrushSide *> {
		int Num() const { return int( size() ); }
		void Append( idBrushSide *s ) { push_back( s ); }
	} sides;
	idVec3 bounds[2];
	bool windingsValid = true;
	~idBrush() { for ( auto *s : sides ) delete s; }
	void AddBevelsForAxialBox();
};
#include "BrushBevels.inc"

// Extrude a diamond along each axis. The offset from the origin makes a
// 1/32-unit clipping error large enough to defeat plane-distance comparison.
static bool CheckBrush( int axis, float shear, float drift, bool reverse, bool nearAxial = false ) {
	auto rotate = [axis]( idVec3 v ) {
		return idVec3{ v[axis], v[(axis+1)%3], v[(axis+2)%3] };
	};
	idBrush brush;
	brush.bounds[0] = rotate( {-24, -24, -512} );
	brush.bounds[1] = rotate( {24, 24+shear, -464} );
	idVec3 base[] = { {0,-24,-512}, {24,0,-512}, {0,24,-512}, {-24,0,-512} };
	// The existing axial tolerance accepts this face as the -Y support.
	if ( nearAxial ) base[1].y = -23.75f;
	idVec3 p[8];
	for ( int i = 0; i < 4; i++ ) {
		p[i] = rotate( base[i] );
		p[i+4] = rotate( {base[i].x, base[i].y+shear, -464} );
	}
	const int faces[][4] = {
		{3,2,1,0}, {4,5,6,7}, {0,1,5,4}, {1,2,6,5}, {2,3,7,6}, {3,0,4,7}
	};
	for ( const auto &face : faces ) {
		const idVec3 a = p[face[0]];
		idVec3 n = ( p[face[1]] - a ).Cross( p[face[2]] - a );
		n.Normalize();
		auto *side = new idBrushSide( {n, n.Dot( a )}, -1 );
		side->winding = new idWinding;
		for ( int index : face ) {
			idVec3 point = p[index];
			if ( index == 4 ) point = rotate( {0, -24 + shear + drift, -464} );
			side->winding->push_back( point );
		}
		brush.sides.Append( side );
	}
	if ( reverse ) std::reverse( brush.sides.begin(), brush.sides.end() );
	brush.AddBevelsForAxialBox();
	// Four additional axial supports suffice for a straight prism.
	const int expected = nearAxial ? 9 : 10;
	if ( shear == 0 && brush.sides.Num() != expected ) {
		std::fprintf( stderr, "axis=%d drift=%g reverse=%d: expected %d planes, got %d\n",
			axis, drift, reverse, expected, brush.sides.Num() );
		return false;
	}
	auto hasSupport = [&]( idVec3 n ) {
		n.Normalize();
		float d = n.Dot( p[0] );
		for ( auto v : p ) d = std::max( d, n.Dot( v ) );
		for ( auto *s : brush.sides ) {
			if ( s->plane.Compare( {n, d}, 0.00001f, 0.001f ) ) return true;
		}
		return false;
	};
	for ( float sign : {-1.0f, 1.0f} ) {
		const bool checkY = !nearAxial || sign > 0;
		if ( !hasSupport( rotate( {sign, 0, 0} ) ) ||
			 ( checkY && !hasSupport( rotate( {0, sign, 0} ) ) ) ||
			 ( shear != 0 && !hasSupport( rotate( {0, sign * 48, -sign * shear} ) ) ) ) {
			std::fprintf( stderr, "missing support for axis=%d shear=%g sign=%g\n", axis, shear, sign );
			return false;
		}
	}
	return true;
}

int main() {
	for ( int axis = 0; axis < 3; axis++ ) {
		for ( bool reverse : {false,true} ) {
			if ( !CheckBrush( axis, 0, 0, reverse ) ||
				 !CheckBrush( axis, 0, 0.03125f, reverse ) ||
				 !CheckBrush( axis, 0, 0, reverse, true ) ||
				 !CheckBrush( axis, 8, 0, reverse ) ) return EXIT_FAILURE;
		}
	}
	return EXIT_SUCCESS;
}
