#include "src/renderer/LightProfileCore.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

/*
	LightProfileCoreTest <profile directory> [--fuzz <iterations> [seed]]
	LightProfileCoreTest --images <profile.ies> <out prefix> <rotate> <intensity> <reference candela>
		<radius x y z> <target x y z> <right x y z> <up x y z>

	The second form writes <out prefix>.point.rgba and <out prefix>.projected.rgba
	for light_profile_reference.py to compare with its own arithmetic.
*/

using namespace openq4;

static int g_failures = 0;

#define CHECK( cond, msg ) do { \
	if ( !( cond ) ) { \
		std::fprintf( stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg ); \
		g_failures++; \
	} \
} while ( 0 )

static bool Near( const double a, const double b, const double tolerance ) {
	return std::fabs( a - b ) <= tolerance;
}

static bool ReadFile( const std::string &path, std::string &out ) {
	out.clear();
	FILE *file = std::fopen( path.c_str(), "rb" );
	if ( file == NULL ) {
		return false;
	}
	char buffer[4096];
	size_t got = 0;
	while ( ( got = std::fread( buffer, 1, sizeof( buffer ), file ) ) > 0 ) {
		out.append( buffer, got );
	}
	std::fclose( file );
	return true;
}

static lightProfileError_t Parse( const std::string &text, lightProfile_t &profile ) {
	// An exact heap copy, so a read past the end is one an address checker sees.
	std::vector<char> copy( text.begin(), text.end() );
	return LightProfile_Parse( copy.empty() ? NULL : &copy[0], copy.size(), profile );
}

static lightProfileError_t ParseError( const std::string &text ) {
	lightProfile_t profile;
	const lightProfileError_t error = Parse( text, profile );
	if ( error != LIGHT_PROFILE_OK ) {
		CHECK( profile.vertical.empty() && profile.horizontal.empty() && profile.candela.empty() && profile.maxCandela == 0.0,
			"a refused file must leave an empty profile" );
	}
	return error;
}

static std::string Replace( std::string text, const std::string &from, const std::string &to ) {
	const size_t at = text.find( from );
	CHECK( at != std::string::npos, from.c_str() );
	return at == std::string::npos ? text : text.replace( at, from.size(), to );
}

// Three vertical by two horizontal angles with a value of its own in each place.
static const char *SMALL_PROFILE =
	"IESNA:LM-63-1995\n"
	"[TEST] small\n"
	"TILT=NONE\n"
	"1 1000 2.0 3 2 1 2 0.5 0.25 0.1\n"
	"0.5 0.75 100\n"
	"0 45 90\n"
	"0 90\n"
	"100 50 10\n"
	"100 80 0\n";

static void TestNumbers() {
	static const struct {
		const char *	text;
		double			value;
	} good[] = {
		{ "0", 0.0 }, { "1", 1.0 }, { "-1", -1.0 }, { "+2.5", 2.5 }, { ".5", 0.5 }, { "5.", 5.0 }, { "0.1", 0.1 },
		{ "1e3", 1000.0 }, { "1.25E+02", 125.0 }, { "12.5e-1", 1.25 }, { "007", 7.0 }, { "1e-300", 1e-300 }, { "0e999", 0.0 },
		{ "123.456", 123.456 }, { "1e-999999999999", 0.0 }
	};
	for ( size_t i = 0; i < sizeof( good ) / sizeof( good[0] ); i++ ) {
		double value = -99.0;
		CHECK( LightProfile_ParseNumber( good[i].text, std::strlen( good[i].text ), value ), good[i].text );
		CHECK( Near( value, good[i].value, std::fabs( good[i].value ) * 1e-14 ), good[i].text );
	}
	static const char *bad[] = {
		"", "+", "-", ".", "e5", "1e", "1e+", "1.2.3", "1,2", "0x10", "nan", "NaN", "inf", "-inf", "INFINITY", "1e31", "1e999999999999",
		"1.0f", "1 ", " 1", "--1", "1-1", "1d3", "12345678901234567890123456789012345678901"
	};
	for ( size_t i = 0; i < sizeof( bad ) / sizeof( bad[0] ); i++ ) {
		double value = -99.0;
		CHECK( !LightProfile_ParseNumber( bad[i], std::strlen( bad[i] ), value ), bad[i] );
	}
}

static void TestSmallProfile() {
	lightProfile_t profile;
	CHECK( Parse( SMALL_PROFILE, profile ) == LIGHT_PROFILE_OK, "the small profile must parse" );
	if ( profile.candela.size() != 6 ) {
		CHECK( false, "the small profile holds six values" );
		return;
	}
	CHECK( profile.revision == LIGHT_PROFILE_REVISION_1995, "revision" );
	CHECK( profile.symmetry == LIGHT_PROFILE_SYMMETRY_QUADRANT, "symmetry" );
	CHECK( profile.lampCount == 1 && profile.lumensPerLamp == 1000.0 && profile.inputWatts == 100.0, "lamp data" );
	CHECK( Near( profile.widthMeters, 0.5, 1e-12 ) && Near( profile.lengthMeters, 0.25, 1e-12 ) && Near( profile.heightMeters, 0.1, 1e-12 ),
		"metres stay metres" );
	// multiplier 2.0 and ballast factor 0.5; the 1995 revision reserves the third factor
	CHECK( Near( profile.candelaScale, 1.0, 1e-12 ) && Near( profile.maxCandela, 100.0, 1e-12 ), "factors" );

	CHECK( Near( LightProfile_Candela( profile, 0.0, 0.0 ), 100.0, 1e-9 ), "nadir" );
	CHECK( Near( LightProfile_Candela( profile, 45.0, 0.0 ), 50.0, 1e-9 ), "a grid point" );
	CHECK( Near( LightProfile_Candela( profile, 22.5, 0.0 ), 75.0, 1e-9 ), "between vertical angles" );
	CHECK( Near( LightProfile_Candela( profile, 45.0, 45.0 ), 65.0, 1e-9 ), "between horizontal angles" );
	CHECK( Near( LightProfile_Candela( profile, 67.5, 22.5 ), ( 30.0 * 3 + 40.0 ) / 4.0, 1e-9 ), "between both" );
	CHECK( Near( LightProfile_Candela( profile, 90.0, 0.0 ), 10.0, 1e-9 ), "the last vertical angle" );
	CHECK( LightProfile_Candela( profile, 91.0, 0.0 ) == 0.0, "nothing above the measured range" );
	const double angles[] = { 30.0, 150.0, 210.0, 330.0, -30.0, 390.0, 750.0, -210.0 };
	for ( size_t i = 0; i < sizeof( angles ) / sizeof( angles[0] ); i++ ) {
		CHECK( Near( LightProfile_Candela( profile, 45.0, angles[i] ), 60.0, 1e-9 ), "every quadrant mirrors the measured one" );
	}

	CHECK( Near( LightProfile_ImageScale( profile, 1.0, 0.0 ), 0.01, 1e-12 ), "the peak is 1 without a reference" );
	CHECK( Near( LightProfile_ImageScale( profile, 2.0, 400.0 ), 0.005, 1e-12 ), "a reference candela replaces the peak" );
}

static void TestRevisions() {
	lightProfile_t profile;
	const std::string small( SMALL_PROFILE );
	CHECK( Parse( Replace( small, "IESNA:LM-63-1995", "IESNA:LM-63-2002" ), profile ) == LIGHT_PROFILE_OK
		&& profile.revision == LIGHT_PROFILE_REVISION_2002 && Near( profile.maxCandela, 100.0, 1e-12 ), "2002" );
	CHECK( Parse( Replace( small, "IESNA:LM-63-1995", "IESNA91" ), profile ) == LIGHT_PROFILE_OK
		&& profile.revision == LIGHT_PROFILE_REVISION_1991 && Near( profile.maxCandela, 75.0, 1e-12 ), "1991 applies the ballast-lamp factor" );
	CHECK( Parse( Replace( small, "IESNA:LM-63-1995\n", "" ), profile ) == LIGHT_PROFILE_OK
		&& profile.revision == LIGHT_PROFILE_REVISION_1986 && Near( profile.maxCandela, 75.0, 1e-12 ), "1986 has no identification" );
	CHECK( Parse( Replace( small, "IESNA:LM-63-1995\n[TEST] small\n", "" ), profile ) == LIGHT_PROFILE_OK
		&& profile.revision == LIGHT_PROFILE_REVISION_1986, "labels are optional" );
	CHECK( ParseError( Replace( small, "IESNA:LM-63-1995", "IES:LM-63-2019" ) ) == LIGHT_PROFILE_ERROR_UNKNOWN_REVISION, "2019 is refused by name" );
	CHECK( ParseError( Replace( small, "IESNA:LM-63-1995", "IESNA:LM-63-1995X" ) ) == LIGHT_PROFILE_ERROR_UNKNOWN_REVISION, "an unknown tail is refused" );

	// line ends, separators and the DOS end-of-file mark
	std::string dos;
	std::string mac;
	std::string commas;
	for ( size_t i = 0; i < small.size(); i++ ) {
		dos += small[i] == '\n' ? std::string( "\r\n" ) : std::string( 1, small[i] );
		mac += small[i] == '\n' ? '\r' : small[i];
	}
	commas = Replace( small, "100 50 10\n100 80 0", "100,50, 10,100\t80 ,\n0" );
	CHECK( Parse( dos + '\x1a', profile ) == LIGHT_PROFILE_OK && profile.candela.size() == 6, "CR LF and Ctrl-Z" );
	CHECK( Parse( mac, profile ) == LIGHT_PROFILE_OK && profile.candela.size() == 6, "CR" );
	CHECK( Parse( commas, profile ) == LIGHT_PROFILE_OK && profile.candela.size() == 6 && profile.candela[5] == 0.0, "commas" );
	CHECK( Parse( small.substr( 0, small.size() - 1 ), profile ) == LIGHT_PROFILE_OK, "no final line end" );
	CHECK( Parse( Replace( Replace( small, " 1 2 0.5", " 1 1 0.5" ), "TILT=NONE", "TILT= NONE " ), profile ) == LIGHT_PROFILE_OK
		&& Near( profile.widthMeters, 0.1524, 1e-12 ), "feet become metres" );
}

static void TestTilt() {
	lightProfile_t profile;
	const std::string small( SMALL_PROFILE );
	CHECK( Parse( Replace( small, "TILT=NONE", "TILT=INCLUDE\n1\n3\n0 45 90\n1.0 0.95 0.9" ), profile ) == LIGHT_PROFILE_OK
		&& profile.tiltIncluded && Near( profile.maxCandela, 100.0, 1e-12 ), "a tilt table is read and not applied" );
	CHECK( ParseError( Replace( small, "TILT=NONE", "TILT=lamp.tlt" ) ) == LIGHT_PROFILE_ERROR_TILT_FILE, "a separate tilt file" );
	CHECK( ParseError( Replace( small, "TILT=NONE", "TILT=" ) ) == LIGHT_PROFILE_ERROR_TILT, "an empty tilt" );
	CHECK( ParseError( Replace( small, "TILT=NONE", "TILT=INCLUDE\n4\n1\n0\n1" ) ) == LIGHT_PROFILE_ERROR_TILT, "tilt geometry" );
	CHECK( ParseError( Replace( small, "TILT=NONE", "TILT=INCLUDE\n1\n0" ) ) == LIGHT_PROFILE_ERROR_TILT, "an empty tilt table" );
	CHECK( ParseError( Replace( small, "TILT=NONE", "TILT=INCLUDE\n1\n1000000000" ) ) == LIGHT_PROFILE_ERROR_TILT, "a huge tilt table" );
	CHECK( ParseError( Replace( small, "TILT=NONE", "TILT=INCLUDE\n1\n2\n45 0\n1 1" ) ) == LIGHT_PROFILE_ERROR_TILT, "unsorted tilt angles" );
	CHECK( ParseError( Replace( small, "TILT=NONE", "TILT=INCLUDE\n1\n2\n0 45\n1 -1" ) ) == LIGHT_PROFILE_ERROR_TILT, "a negative tilt factor" );
	CHECK( ParseError( "IESNA91\nTILT=INCLUDE\n1\n3\n0 45" ) == LIGHT_PROFILE_ERROR_TRUNCATED, "a truncated tilt table" );
}

static void TestRefusals() {
	const std::string small( SMALL_PROFILE );
	const std::string numbers( "1 1000 2.0 3 2 1 2 0.5 0.25 0.1" );
	lightProfile_t profile;
	CHECK( LightProfile_Parse( NULL, 10, profile ) == LIGHT_PROFILE_ERROR_EMPTY, "no data" );
	CHECK( ParseError( "" ) == LIGHT_PROFILE_ERROR_EMPTY, "an empty file" );
	CHECK( ParseError( "\x1a" ) == LIGHT_PROFILE_ERROR_HEADER, "only an end-of-file mark" );
	CHECK( ParseError( std::string( static_cast<size_t>( LIGHT_PROFILE_MAX_FILE_BYTES ) + 1, ' ' ) ) == LIGHT_PROFILE_ERROR_TOO_LARGE, "an oversized file" );
	CHECK( ParseError( small + std::string( 1, '\0' ) + "x" ) == LIGHT_PROFILE_ERROR_NOT_TEXT, "a zero byte" );
	CHECK( ParseError( "hello\nworld\n" ) == LIGHT_PROFILE_ERROR_HEADER, "no TILT line" );
	CHECK( ParseError( "IESNA91\n" + std::string( 2000, 'x' ) + "\nTILT=NONE\n" ) == LIGHT_PROFILE_ERROR_HEADER, "a label too long" );
	std::string manyLabels = "IESNA91\n";
	for ( int i = 0; i < 600; i++ ) {
		manyLabels += "[OTHER] x\n";
	}
	CHECK( ParseError( manyLabels + "TILT=NONE\n" ) == LIGHT_PROFILE_ERROR_HEADER, "too many labels" );

	for ( size_t length = 0; length < small.size() - 2; length++ ) {
		CHECK( ParseError( small.substr( 0, length ) ) != LIGHT_PROFILE_OK, "every truncation must be refused" );
	}
	static const struct {
		const char *		from;
		const char *		to;
		lightProfileError_t	error;
	} cases[] = {
		{ "1 1000", "0 1000", LIGHT_PROFILE_ERROR_LAMP_COUNT },
		{ "1 1000", "1.5 1000", LIGHT_PROFILE_ERROR_LAMP_COUNT },
		{ "1 1000", "-1 1000", LIGHT_PROFILE_ERROR_LAMP_COUNT },
		{ "1 1000", "1 lots", LIGHT_PROFILE_ERROR_NUMBER },
		{ "2.0 3 2", "0 3 2", LIGHT_PROFILE_ERROR_MULTIPLIER },
		{ "2.0 3 2", "-2 3 2", LIGHT_PROFILE_ERROR_MULTIPLIER },
		{ "2.0 3 2", "nan 3 2", LIGHT_PROFILE_ERROR_NUMBER },
		{ "2.0 3 2", "inf 3 2", LIGHT_PROFILE_ERROR_NUMBER },
		{ "2.0 3 2", "1e29 3 2", LIGHT_PROFILE_ERROR_MULTIPLIER },
		{ "2.0 3 2", "2.0 0 2", LIGHT_PROFILE_ERROR_ANGLE_COUNT },
		{ "2.0 3 2", "2.0 1 2", LIGHT_PROFILE_ERROR_ANGLE_COUNT },
		{ "2.0 3 2", "2.0 3 0", LIGHT_PROFILE_ERROR_ANGLE_COUNT },
		{ "2.0 3 2", "2.0 2000000000 2", LIGHT_PROFILE_ERROR_ANGLE_COUNT },
		{ "2.0 3 2", "2.0 3 -2", LIGHT_PROFILE_ERROR_ANGLE_COUNT },
		{ "2.0 3 2", "2.0 1801 721", LIGHT_PROFILE_ERROR_ANGLE_COUNT },
		{ "2.0 3 2", "2.0 1000 200", LIGHT_PROFILE_ERROR_TRUNCATED },
		{ "3 2 1 2", "3 2 2 2", LIGHT_PROFILE_ERROR_TYPE_B },
		{ "3 2 1 2", "3 2 3 2", LIGHT_PROFILE_ERROR_TYPE_A },
		{ "3 2 1 2", "3 2 4 2", LIGHT_PROFILE_ERROR_TYPE },
		{ "3 2 1 2", "3 2 1 3", LIGHT_PROFILE_ERROR_UNITS },
		{ "0.5 0.75 100", "0 0.75 100", LIGHT_PROFILE_ERROR_MULTIPLIER },
		{ "0 45 90", "0 90 45", LIGHT_PROFILE_ERROR_VERTICAL_ANGLES },
		{ "0 45 90", "0 45 45", LIGHT_PROFILE_ERROR_VERTICAL_ANGLES },
		{ "0 45 90", "10 45 90", LIGHT_PROFILE_ERROR_VERTICAL_ANGLES },
		{ "0 45 90", "0 45 120", LIGHT_PROFILE_ERROR_VERTICAL_ANGLES },
		{ "0 45 90", "-90 0 90", LIGHT_PROFILE_ERROR_VERTICAL_ANGLES },
		{ "0 90\n100", "0 0\n100", LIGHT_PROFILE_ERROR_HORIZONTAL_ANGLES },
		{ "0 90\n100", "0 120\n100", LIGHT_PROFILE_ERROR_HORIZONTAL_ANGLES },
		{ "0 90\n100", "90 180\n100", LIGHT_PROFILE_ERROR_HORIZONTAL_ANGLES },
		{ "0 90\n100", "0 400\n100", LIGHT_PROFILE_ERROR_HORIZONTAL_ANGLES },
		{ "100 80 0", "100 -80 0", LIGHT_PROFILE_ERROR_CANDELA },
		{ "100 80 0", "100 1e20 0", LIGHT_PROFILE_ERROR_CANDELA },
		{ "100 80 0", "100 NaN 0", LIGHT_PROFILE_ERROR_NUMBER },
		{ "100 80 0", "100 80", LIGHT_PROFILE_ERROR_TRUNCATED },
		{ "100 80 0", "100 80 0 5", LIGHT_PROFILE_ERROR_TRAILING_DATA },
		{ "100 50 10\n100 80 0", "0 0 0\n0 0 0", LIGHT_PROFILE_ERROR_DARK },
	};
	for ( size_t i = 0; i < sizeof( cases ) / sizeof( cases[0] ); i++ ) {
		const lightProfileError_t error = ParseError( Replace( small, cases[i].from, cases[i].to ) );
		if ( error != cases[i].error ) {
			std::fprintf( stderr, "FAIL: '%s' as '%s' gave \"%s\", expected \"%s\"\n", cases[i].from, cases[i].to,
				LightProfile_ErrorString( error ), LightProfile_ErrorString( cases[i].error ) );
			g_failures++;
		}
	}
	for ( int i = 0; i < LIGHT_PROFILE_ERROR_COUNT; i++ ) {
		CHECK( std::strcmp( LightProfile_ErrorString( static_cast<lightProfileError_t>( i ) ), "unknown error" ) != 0, "every error has a text" );
	}
}

static void TestFolding() {
	for ( int i = -720; i <= 720; i += 15 ) {
		const double angle = static_cast<double>( i );
		const double turn = angle * LIGHT_PROFILE_PI / 180.0;
		CHECK( LightProfile_FoldHorizontal( LIGHT_PROFILE_SYMMETRY_ROTATIONAL, angle ) == 0.0, "rotational" );
		const double quadrant = LightProfile_FoldHorizontal( LIGHT_PROFILE_SYMMETRY_QUADRANT, angle );
		CHECK( quadrant >= 0.0 && quadrant <= 90.0
			&& Near( std::cos( quadrant * LIGHT_PROFILE_PI / 180.0 ), std::fabs( std::cos( turn ) ), 1e-9 ), "quadrant" );
		const double bilateral = LightProfile_FoldHorizontal( LIGHT_PROFILE_SYMMETRY_BILATERAL, angle );
		CHECK( bilateral >= 0.0 && bilateral <= 180.0
			&& Near( std::cos( bilateral * LIGHT_PROFILE_PI / 180.0 ), std::cos( turn ), 1e-9 ), "bilateral about 0-180" );
		const double sideways = LightProfile_FoldHorizontal( LIGHT_PROFILE_SYMMETRY_BILATERAL_90, angle );
		CHECK( sideways >= 90.0 && sideways <= 270.0
			&& Near( std::sin( sideways * LIGHT_PROFILE_PI / 180.0 ), std::sin( turn ), 1e-9 ), "bilateral about 90-270" );
		const double full = LightProfile_FoldHorizontal( LIGHT_PROFILE_SYMMETRY_NONE, angle );
		CHECK( full >= 0.0 && full < 360.0 && Near( std::sin( full * LIGHT_PROFILE_PI / 180.0 ), std::sin( turn ), 1e-9 ), "none" );
	}
}

static double SampleClamped( const std::vector<unsigned char> &rgba, const int size, const double u, const double v ) {
	const double x = std::max( 0.0, std::min( size - 1.0, u * size - 0.5 ) );
	const double y = std::max( 0.0, std::min( size - 1.0, v * size - 0.5 ) );
	const int x0 = std::min( static_cast<int>( x ), size - 2 );
	const int y0 = std::min( static_cast<int>( y ), size - 2 );
	const double fx = x - x0;
	const double fy = y - y0;
	const unsigned char *row0 = &rgba[( static_cast<size_t>( y0 ) * size + x0 ) * 4];
	const unsigned char *row1 = row0 + size * 4;
	return ( ( row0[0] * ( 1 - fx ) + row0[4] * fx ) * ( 1 - fy ) + ( row1[0] * ( 1 - fx ) + row1[4] * fx ) * fy ) / 255.0;
}

static void PointFrame( lightProfileFrame_t &frame ) {
	const double nadir[3] = { 0.0, 0.0, -1.0 };
	const double c0[3] = { 1.0, 0.0, 0.0 };
	CHECK( LightProfile_FrameFromAxes( nadir, c0, frame ), "the frame of a point light" );
}

static void TestPolarWire( const lightProfile_t &profile, const char *name ) {
	lightProfileFrame_t frame;
	PointFrame( frame );
	const double rotate = 40.0;
	int segments = 0;
	int wrong = 0;
	double longest = 0.0;
	LightProfile_PolarWire( profile, frame, rotate, 24, 48, [&]( const double from[3], const double to[3] ) {
		segments++;
		const double *ends[2] = { from, to };
		for ( int i = 0; i < 2; i++ ) {
			const double length = std::sqrt( LightProfile_Dot( ends[i], ends[i] ) );
			longest = std::max( longest, length );
			if ( length > 1.0e-6 && std::fabs( LightProfile_CandelaInDirection( profile, frame, rotate, ends[i] ) - length * profile.maxCandela )
					> 1.0e-6 * profile.maxCandela ) {
				wrong++;
			}
		}
	} );
	CHECK( segments == 24 * ( 48 + 5 ), name );
	CHECK( wrong == 0 && longest > 0.5 && longest <= 1.0 + 1.0e-12, name );
}

static void TestImages( const lightProfile_t &profile, const char *name ) {
	const int size = LIGHT_PROFILE_IMAGE_SIZE;
	const double scale = LightProfile_ImageScale( profile, 1.0, 0.0 );
	std::vector<unsigned char> rgba( static_cast<size_t>( size ) * size * 4 );
	lightProfileFrame_t frame;
	PointFrame( frame );
	CHECK( Near( frame.c90[1], 1.0, 1e-12 ), "horizontal angle 90 of a point light is its +Y" );

	// a point light: the lookup of any direction gives that direction's candela
	const double radii[3] = { 300.0, 200.0, 150.0 };
	const double rotate = 25.0;
	LightProfile_BakePoint( profile, frame, radii, rotate, scale, size, &rgba[0] );
	for ( int j = 0; j < size; j++ ) {
		CHECK( rgba[static_cast<size_t>( j ) * size * 4] == rgba[( static_cast<size_t>( j ) * size + size - 1 ) * 4], "the seam columns agree" );
	}
	double worst = 0.0;
	double total = 0.0;
	int samples = 0;
	for ( int i = 0; i < 4000; i++ ) {
		const double z = 1.0 - 2.0 * ( i + 0.5 ) / 4000.0;
		const double around = i * 2.399963229728653;
		const double radial = std::sqrt( 1.0 - z * z );
		const double box[3] = { radial * std::cos( around ), radial * std::sin( around ), z };
		const double world[3] = { box[0] * radii[0], box[1] * radii[1], box[2] * radii[2] };
		double uv[2];
		LightProfile_PointImageUV( box, size, uv );
		CHECK( uv[0] >= 0.0 && uv[0] <= 1.0 && uv[1] >= 0.0 && uv[1] <= 1.0, "the lookup stays inside the image" );
		const double expected = LightProfile_CandelaInDirection( profile, frame, rotate, world ) * scale;
		const double error = std::fabs( SampleClamped( rgba, size, uv[0], uv[1] ) - expected );
		// the file ends in a step at its last vertical angle, which no filter follows
		const double vertical = std::atan2( std::sqrt( world[0] * world[0] + world[1] * world[1] ), -world[2] ) * 180.0 / LIGHT_PROFILE_PI;
		if ( std::fabs( vertical - profile.vertical.back() ) < 2.0 ) {
			continue;
		}
		worst = std::max( worst, error );
		total += error;
		samples++;
	}
	if ( worst > 0.02 || total / samples > 0.004 ) {
		std::fprintf( stderr, "FAIL: %s point image: worst error %g, mean %g\n", name, worst, total / samples );
		g_failures++;
	}

	// a projected light aimed along +X with an off-axis target: the planes address the directions they were baked for
	const double planeS[3] = { 0.55, -0.5, 0.0 };
	const double planeT[3] = { 0.45, 0.0, -0.6 };
	const double planeQ[3] = { 1.0, 0.0, 0.0 };
	double rays[3][3];
	CHECK( LightProfile_ProjectionRays( planeS, planeT, planeQ, rays ), "the planes enclose a volume" );
	const double target[3] = { 1.0, 0.1, -0.08333333333333 };
	const double right[3] = { 0.0, -1.0, 0.0 };
	CHECK( LightProfile_FrameFromAxes( target, right, frame ), "the frame of a projected light" );
	CHECK( Near( LightProfile_Dot( frame.nadir, frame.c0 ), 0.0, 1e-12 ) && Near( LightProfile_Dot( frame.nadir, frame.c90 ), 0.0, 1e-12 )
		&& Near( LightProfile_Dot( frame.c90, frame.c90 ), 1.0, 1e-12 ), "an orthonormal frame" );
	LightProfile_BakeProjection( profile, frame, rays, rotate, scale, size, &rgba[0] );
	worst = 0.0;
	for ( int j = 0; j < size; j += 5 ) {
		for ( int i = 0; i < size; i += 5 ) {
			const double s = ( i + 0.5 ) / size;
			const double t = ( j + 0.5 ) / size;
			// the point of the Q = 7 plane that both planes send to s, t
			const double p[3] = { 7.0, 7.0 * ( 0.55 - s ) / 0.5, 7.0 * ( 0.45 - t ) / 0.6 };
			const double expected = LightProfile_CandelaInDirection( profile, frame, rotate, p ) * scale;
			worst = std::max( worst, std::fabs( rgba[( static_cast<size_t>( j ) * size + i ) * 4] / 255.0 - std::min( 1.0, expected ) ) );
		}
	}
	CHECK( worst <= 0.5 / 255.0 + 1e-6, "a projected image holds the candela its own planes look up" );
	double flipped[3][3];
	const double minusQ[3] = { -1.0, 0.0, 0.0 };
	const double minusS[3] = { -0.55, 0.5, 0.0 };
	const double minusT[3] = { -0.45, 0.0, 0.6 };
	CHECK( LightProfile_ProjectionRays( minusS, minusT, minusQ, flipped ), "negated planes are the same planes" );
	CHECK( flipped[0][0] < 0.0 && rays[0][0] > 0.0, "rays run to the side where Q is positive" );
	CHECK( !LightProfile_ProjectionRays( planeS, planeS, planeQ, rays ), "coincident planes enclose nothing" );
}

// Every texel centre is found again from the box direction it was baked for.
static void TestLookup() {
	const int size = LIGHT_PROFILE_IMAGE_SIZE;
	double worst = 0.0;
	for ( int j = 1; j < size - 1; j++ ) {
		for ( int i = 1; i < size - 1; i++ ) {
			const double vertical = LIGHT_PROFILE_PI * j / ( size - 1 );
			const double horizontal = LIGHT_PROFILE_PI * ( 2.0 * i / ( size - 1 ) - 1.0 );
			const double box[3] = { 0.7 * std::sin( vertical ) * std::cos( horizontal ),
				0.7 * std::sin( vertical ) * std::sin( horizontal ), -0.7 * std::cos( vertical ) };
			double uv[2];
			LightProfile_PointImageUV( box, size, uv );
			worst = std::max( worst, std::max( std::fabs( uv[0] * size - ( i + 0.5 ) ), std::fabs( uv[1] * size - ( j + 0.5 ) ) ) );
		}
	}
	CHECK( worst < 1.0e-9, "the lookup finds the texel a direction was baked into" );
}

// `rotate 90` turns the luminaire, so its plane 0 shines where plane 90 did.
static void TestRotation() {
	lightProfile_t profile;
	CHECK( Parse( Replace( Replace( SMALL_PROFILE, "0 90\n", "0 90 180 360\n" ),
		"2.0 3 2 1", "2.0 3 4 1" ) + "20 20 20\n100 50 10\n", profile ) == LIGHT_PROFILE_OK, "a full turn" );
	lightProfileFrame_t frame;
	PointFrame( frame );
	const double toX[3] = { 1.0, 0.0, -1.0 };
	const double toY[3] = { 0.0, 1.0, -1.0 };
	CHECK( Near( LightProfile_CandelaInDirection( profile, frame, 0.0, toX ), 50.0, 1e-9 )
		&& Near( LightProfile_CandelaInDirection( profile, frame, 0.0, toY ), 80.0, 1e-9 ), "unturned" );
	CHECK( Near( LightProfile_CandelaInDirection( profile, frame, 90.0, toY ), 50.0, 1e-9 )
		&& Near( LightProfile_CandelaInDirection( profile, frame, -90.0, toX ), 80.0, 1e-9 ), "turned" );
}

static void TestShapes() {
	int32_t a[3];
	int32_t b[3];
	const double one[3] = { 300.0, 200.0, 100.0 };
	const double two[3] = { 600.0, 400.0, 200.0000001 };
	const double three[3] = { 300.0, 200.0, 100.01 };
	CHECK( LightProfile_QuantizeShape( one, 3, a ) && LightProfile_QuantizeShape( two, 3, b ) && std::memcmp( a, b, sizeof( a ) ) == 0,
		"a light of the same proportions shares an image" );
	CHECK( LightProfile_QuantizeShape( three, 3, b ) && std::memcmp( a, b, sizeof( a ) ) != 0, "other proportions do not" );
	const double zero[3] = { 0.0, 0.0, 0.0 };
	const double broken[3] = { 1.0, std::sqrt( -1.0 ), 1.0 };
	CHECK( !LightProfile_QuantizeShape( zero, 3, a ) && !LightProfile_QuantizeShape( broken, 3, a ), "no shape" );
	lightProfileFrame_t frame;
	const double x[3] = { 1.0, 0.0, 0.0 };
	const double y[3] = { 0.0, 1.0, 0.0 };
	CHECK( !LightProfile_FrameFromAxes( x, x, frame ) && !LightProfile_FrameFromAxes( zero, x, frame ) && LightProfile_FrameFromAxes( x, y, frame ),
		"parallel axes make no frame" );
	CHECK( LightProfile_HashBytes( "ab", 2 ) != LightProfile_HashBytes( "ba", 2 )
		&& LightProfile_HashBytes( "b", 1, LightProfile_HashBytes( "a", 1 ) ) == LightProfile_HashBytes( "ab", 2 ), "content hash" );
}

struct expectedProfile_t {
	const char *			file;
	lightProfileRevision_t	revision;
	lightProfileSymmetry_t	symmetry;
	bool					tilt;
};

static const expectedProfile_t PROFILES[] = {
	{ "symmetric.ies", LIGHT_PROFILE_REVISION_1995, LIGHT_PROFILE_SYMMETRY_ROTATIONAL, false },
	{ "quadrant.ies", LIGHT_PROFILE_REVISION_2002, LIGHT_PROFILE_SYMMETRY_QUADRANT, false },
	{ "bilateral.ies", LIGHT_PROFILE_REVISION_1991, LIGHT_PROFILE_SYMMETRY_BILATERAL, true },
	{ "bilateral90.ies", LIGHT_PROFILE_REVISION_1995, LIGHT_PROFILE_SYMMETRY_BILATERAL_90, false },
	{ "asymmetric.ies", LIGHT_PROFILE_REVISION_1986, LIGHT_PROFILE_SYMMETRY_NONE, false },
};

/*
	Mutated profiles.  Whatever the parser accepts must be safe to sample and to
	bake; whatever it refuses must leave nothing behind.
*/
static uint32_t g_random = 1;

static uint32_t Random( const uint32_t limit ) {
	g_random ^= g_random << 13;
	g_random ^= g_random >> 17;
	g_random ^= g_random << 5;
	return g_random % limit;
}

static void CheckAccepted( const lightProfile_t &profile ) {
	bool sound = profile.vertical.size() >= 2 && !profile.horizontal.empty()
		&& profile.candela.size() == profile.vertical.size() * profile.horizontal.size()
		&& profile.candela.size() <= static_cast<size_t>( LIGHT_PROFILE_MAX_CANDELA_VALUES )
		&& std::isfinite( profile.maxCandela ) && profile.maxCandela > 0.0;
	for ( size_t i = 0; sound && i < profile.candela.size(); i++ ) {
		sound = std::isfinite( profile.candela[i] ) && profile.candela[i] >= 0.0 && profile.candela[i] <= profile.maxCandela;
	}
	for ( size_t i = 1; sound && i < profile.vertical.size(); i++ ) {
		sound = profile.vertical[i] > profile.vertical[i - 1];
	}
	for ( size_t i = 1; sound && i < profile.horizontal.size(); i++ ) {
		sound = profile.horizontal[i] > profile.horizontal[i - 1];
	}
	CHECK( sound, "an accepted profile must be sound" );
	if ( !sound ) {
		return;
	}
	for ( int i = 0; i < 32; i++ ) {
		const double candela = LightProfile_Candela( profile, Random( 18001 ) / 100.0, Random( 144001 ) / 100.0 - 720.0 );
		CHECK( std::isfinite( candela ) && candela >= 0.0 && candela <= profile.maxCandela * ( 1.0 + 1e-12 ), "a sample must be in range" );
	}
	lightProfileFrame_t frame;
	PointFrame( frame );
	unsigned char image[8 * 8 * 4];
	const double radii[3] = { 1.0 + Random( 500 ), 1.0 + Random( 500 ), 1.0 + Random( 500 ) };
	LightProfile_BakePoint( profile, frame, radii, Random( 360 ), LightProfile_ImageScale( profile, 1.0, 0.0 ), 8, image );
}

static void Fuzz( const std::vector<std::string> &seeds, const long iterations, const uint32_t seed ) {
	static const char *tokens[] = {
		"nan", "inf", "-1", "0", "1e308", "1e-308", "99999999999", "2147483648", "-2147483648", "4294967296", "0x7fffffff", "1801", "721",
		"TILT=", "TILT=NONE", "TILT=INCLUDE", "IESNA91", "IES:LM-63-2019", "\r", "\r\n", ",", ",,,", "\t", "360", "270", "90", "180", "\x1a", "-0", "1.", "."
	};
	g_random = seed != 0 ? seed : 1;
	long accepted = 0;
	for ( long n = 0; n < iterations; n++ ) {
		std::string text = seeds[Random( static_cast<uint32_t>( seeds.size() ) )];
		const int edits = 1 + static_cast<int>( Random( 6 ) );
		for ( int e = 0; e < edits; e++ ) {
			if ( text.empty() ) {
				text = "1";
			}
			const size_t at = Random( static_cast<uint32_t>( text.size() ) );
			switch ( Random( 8 ) ) {
			case 0:
				text[at] = static_cast<char>( Random( 256 ) );
				break;
			case 1:
				text[at] = "0123456789.-+eE, \n"[Random( 18 )];
				break;
			case 2:
				text.erase( at, 1 + Random( 40 ) );
				break;
			case 3:
				text.resize( at );
				break;
			case 4:
				text.insert( at, tokens[Random( static_cast<uint32_t>( sizeof( tokens ) / sizeof( tokens[0] ) ) )] );
				break;
			case 5: {
				// replace a whole token
				size_t begin = at;
				while ( begin > 0 && !LightProfile_IsSeparator( text[begin - 1] ) ) {
					begin--;
				}
				size_t end = at;
				while ( end < text.size() && !LightProfile_IsSeparator( text[end] ) ) {
					end++;
				}
				text.replace( begin, end - begin, tokens[Random( static_cast<uint32_t>( sizeof( tokens ) / sizeof( tokens[0] ) ) )] );
				break;
			}
			case 6: {
				const std::string piece = text.substr( at, 1 + Random( 60 ) );
				text.insert( Random( static_cast<uint32_t>( text.size() ) ), piece );
				break;
			}
			default: {
				const std::string &other = seeds[Random( static_cast<uint32_t>( seeds.size() ) )];
				text = text.substr( 0, at ) + other.substr( Random( static_cast<uint32_t>( other.size() ) ) );
				break;
			}
			}
		}
		lightProfile_t profile;
		if ( Parse( text, profile ) == LIGHT_PROFILE_OK ) {
			accepted++;
			CheckAccepted( profile );
		} else {
			CHECK( profile.vertical.empty() && profile.horizontal.empty() && profile.candela.empty(), "a refused file must leave an empty profile" );
		}
	}
	std::printf( "LightProfileCoreTest: %ld mutated profiles from seed %u, %ld accepted\n", iterations, static_cast<unsigned>( seed ), accepted );
	CHECK( iterations < 1000 || ( accepted > 0 && accepted < iterations ), "the mutations must reach both outcomes" );
}

static bool WriteFile( const std::string &path, const std::vector<unsigned char> &data ) {
	FILE *file = std::fopen( path.c_str(), "wb" );
	if ( file == NULL ) {
		return false;
	}
	const bool ok = std::fwrite( &data[0], 1, data.size(), file ) == data.size();
	return std::fclose( file ) == 0 && ok;
}

// The planes R_SetLightProject derives for a projected light, relative to its origin.
static void ProjectedPlanes( const double target[3], const double right[3], const double up[3], double s[3], double t[3], double q[3] ) {
	double unitRight[3] = { right[0], right[1], right[2] };
	double unitUp[3] = { up[0], up[1], up[2] };
	const double rightLength = std::sqrt( LightProfile_Dot( right, right ) );
	const double upLength = std::sqrt( LightProfile_Dot( up, up ) );
	LightProfile_Normalize( unitRight );
	LightProfile_Normalize( unitUp );
	LightProfile_Cross( unitUp, unitRight, q );
	LightProfile_Normalize( q );
	double distance = LightProfile_Dot( target, q );
	const double side = distance < 0.0 ? -1.0 : 1.0;
	distance *= side;
	for ( int i = 0; i < 3; i++ ) {
		q[i] *= side;
		s[i] = unitRight[i] * 0.5 * distance / rightLength;
		t[i] = -unitUp[i] * 0.5 * distance / upLength;
	}
	const double offsetS = 0.5 - LightProfile_Dot( target, s ) / distance;
	const double offsetT = 0.5 - LightProfile_Dot( target, t ) / distance;
	for ( int i = 0; i < 3; i++ ) {
		s[i] += offsetS * q[i];
		t[i] += offsetT * q[i];
	}
}

static int WriteImages( char **argv ) {
	std::string text;
	lightProfile_t profile;
	if ( !ReadFile( argv[0], text ) ) {
		std::fprintf( stderr, "cannot read %s\n", argv[0] );
		return 1;
	}
	const lightProfileError_t error = Parse( text, profile );
	if ( error != LIGHT_PROFILE_OK ) {
		std::fprintf( stderr, "%s: %s\n", argv[0], LightProfile_ErrorString( error ) );
		return 1;
	}
	double v[15];
	for ( int i = 0; i < 15; i++ ) {
		v[i] = std::atof( argv[2 + i] );
	}
	const double scale = LightProfile_ImageScale( profile, v[1], v[2] );
	std::vector<unsigned char> rgba( static_cast<size_t>( LIGHT_PROFILE_IMAGE_SIZE ) * LIGHT_PROFILE_IMAGE_SIZE * 4 );
	lightProfileFrame_t frame;
	PointFrame( frame );
	LightProfile_BakePoint( profile, frame, v + 3, v[0], scale, LIGHT_PROFILE_IMAGE_SIZE, &rgba[0] );
	if ( !WriteFile( std::string( argv[1] ) + ".point.rgba", rgba ) ) {
		return 1;
	}
	double s[3];
	double t[3];
	double q[3];
	double rays[3][3];
	ProjectedPlanes( v + 6, v + 9, v + 12, s, t, q );
	if ( !LightProfile_ProjectionRays( s, t, q, rays ) || !LightProfile_FrameFromAxes( v + 6, v + 9, frame ) ) {
		std::fprintf( stderr, "the projected light has no volume\n" );
		return 1;
	}
	LightProfile_BakeProjection( profile, frame, rays, v[0], scale, LIGHT_PROFILE_IMAGE_SIZE, &rgba[0] );
	return WriteFile( std::string( argv[1] ) + ".projected.rgba", rgba ) ? 0 : 1;
}

int main( int argc, char **argv ) {
	if ( argc == 19 && std::strcmp( argv[1], "--images" ) == 0 ) {
		return WriteImages( argv + 2 );
	}
	if ( argc != 2 && !( ( argc == 4 || argc == 5 ) && std::strcmp( argv[2], "--fuzz" ) == 0 ) ) {
		std::fprintf( stderr, "usage: LightProfileCoreTest <profile directory> [--fuzz <iterations> [seed]]\n" );
		return 2;
	}

	TestNumbers();
	TestSmallProfile();
	TestRevisions();
	TestTilt();
	TestRefusals();
	TestFolding();
	TestLookup();
	TestRotation();
	TestShapes();

	std::vector<std::string> seeds( 1, SMALL_PROFILE );
	for ( size_t i = 0; i < sizeof( PROFILES ) / sizeof( PROFILES[0] ); i++ ) {
		std::string text;
		lightProfile_t profile;
		CHECK( ReadFile( std::string( argv[1] ) + "/" + PROFILES[i].file, text ), PROFILES[i].file );
		CHECK( Parse( text, profile ) == LIGHT_PROFILE_OK, PROFILES[i].file );
		if ( profile.candela.empty() ) {
			continue;
		}
		CHECK( profile.revision == PROFILES[i].revision && profile.symmetry == PROFILES[i].symmetry && profile.tiltIncluded == PROFILES[i].tilt,
			PROFILES[i].file );
		TestPolarWire( profile, PROFILES[i].file );
		TestImages( profile, PROFILES[i].file );
		seeds.push_back( text );
	}
	const long iterations = argc >= 4 ? std::atol( argv[3] ) : 20000;
	const uint32_t seed = argc == 5 ? static_cast<uint32_t>( std::strtoul( argv[4], NULL, 10 ) ) : 20261228u;
	Fuzz( seeds, iterations, seed );

	if ( g_failures != 0 ) {
		std::fprintf( stderr, "LightProfileCoreTest: %d failure(s)\n", g_failures );
		return 1;
	}
	std::printf( "LightProfileCoreTest: all checks passed\n" );
	return 0;
}
