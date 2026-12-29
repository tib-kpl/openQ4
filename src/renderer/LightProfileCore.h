#ifndef OPENQ4_LIGHT_PROFILE_CORE_H
#define OPENQ4_LIGHT_PROFILE_CORE_H

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

/*
================================================================================

	Photometric light profiles: a reader for IESNA LM-63 files and the two images
	a renderer samples them through.  Everything here is independent of the
	engine and of the graphics API, so both renderers draw the same bytes.

	A file gives candela on a grid of a vertical angle (0 at the nadir, 180 at
	the zenith) and a horizontal angle around that axis.  A frame of three unit
	vectors ties those angles to a light: the nadir, the direction of horizontal
	angle 0 and the direction of horizontal angle 90.

	The projection of a projected light is baked for its frustum, so the light's
	own s/t planes look it up.  A point light has no projection that covers every
	direction; its image is addressed by angle (LightProfile_PointImageUV).

================================================================================
*/

namespace openq4 {

static const int LIGHT_PROFILE_IMAGE_SIZE = 256;
static const int LIGHT_PROFILE_MAX_FILE_BYTES = 4 * 1024 * 1024;
static const int LIGHT_PROFILE_MAX_HEADER_LINES = 512;
static const int LIGHT_PROFILE_MAX_HEADER_LINE_BYTES = 1024;
static const int LIGHT_PROFILE_MAX_NUMBER_BYTES = 40;
static const int LIGHT_PROFILE_MAX_VERTICAL_ANGLES = 1801;
static const int LIGHT_PROFILE_MAX_HORIZONTAL_ANGLES = 721;
static const int LIGHT_PROFILE_MAX_CANDELA_VALUES = 262144;
static const int LIGHT_PROFILE_MAX_TILT_ANGLES = 181;
static const int LIGHT_PROFILE_MAX_LAMPS = 100000;

static const double LIGHT_PROFILE_PI = 3.14159265358979323846;
static const double LIGHT_PROFILE_ANGLE_EPSILON = 1.0e-4;
static const double LIGHT_PROFILE_MAX_CANDELA = 1.0e12;

enum lightProfileError_t {
	LIGHT_PROFILE_OK = 0,
	LIGHT_PROFILE_ERROR_EMPTY,
	LIGHT_PROFILE_ERROR_TOO_LARGE,
	LIGHT_PROFILE_ERROR_NOT_TEXT,
	LIGHT_PROFILE_ERROR_UNKNOWN_REVISION,
	LIGHT_PROFILE_ERROR_HEADER,
	LIGHT_PROFILE_ERROR_TILT,
	LIGHT_PROFILE_ERROR_TILT_FILE,
	LIGHT_PROFILE_ERROR_TRUNCATED,
	LIGHT_PROFILE_ERROR_NUMBER,
	LIGHT_PROFILE_ERROR_LAMP_COUNT,
	LIGHT_PROFILE_ERROR_MULTIPLIER,
	LIGHT_PROFILE_ERROR_ANGLE_COUNT,
	LIGHT_PROFILE_ERROR_TYPE_A,
	LIGHT_PROFILE_ERROR_TYPE_B,
	LIGHT_PROFILE_ERROR_TYPE,
	LIGHT_PROFILE_ERROR_UNITS,
	LIGHT_PROFILE_ERROR_VERTICAL_ANGLES,
	LIGHT_PROFILE_ERROR_HORIZONTAL_ANGLES,
	LIGHT_PROFILE_ERROR_CANDELA,
	LIGHT_PROFILE_ERROR_DARK,
	LIGHT_PROFILE_ERROR_TRAILING_DATA,
	LIGHT_PROFILE_ERROR_COUNT
};

enum lightProfileRevision_t {
	LIGHT_PROFILE_REVISION_1986 = 0,	// no identification line
	LIGHT_PROFILE_REVISION_1991,
	LIGHT_PROFILE_REVISION_1995,
	LIGHT_PROFILE_REVISION_2002,
	LIGHT_PROFILE_REVISION_COUNT
};

enum lightProfileSymmetry_t {
	LIGHT_PROFILE_SYMMETRY_ROTATIONAL = 0,	// one horizontal angle, 0
	LIGHT_PROFILE_SYMMETRY_QUADRANT,		// 0 to 90, mirrored twice
	LIGHT_PROFILE_SYMMETRY_BILATERAL,		// 0 to 180, mirrored about the 0-180 plane
	LIGHT_PROFILE_SYMMETRY_BILATERAL_90,	// 90 to 270, mirrored about the 90-270 plane
	LIGHT_PROFILE_SYMMETRY_NONE,			// a full turn
	LIGHT_PROFILE_SYMMETRY_COUNT
};

struct lightProfile_t {
	lightProfileRevision_t	revision;
	lightProfileSymmetry_t	symmetry;
	bool					tiltIncluded;		// the file carries a lamp tilt table
	int						lampCount;
	double					lumensPerLamp;		// -1 for absolute photometry
	double					candelaScale;		// every factor already applied to candela
	double					widthMeters;		// negative for a round opening
	double					lengthMeters;
	double					heightMeters;
	double					inputWatts;
	double					maxCandela;
	std::vector<double>		vertical;			// degrees, ascending
	std::vector<double>		horizontal;			// degrees, ascending
	std::vector<double>		candela;			// [horizontal][vertical]
};

// How a light looks at its profile, in light space.
struct lightProfileFrame_t {
	double	nadir[3];
	double	c0[3];
	double	c90[3];
};

inline const char *LightProfile_ErrorString( const lightProfileError_t error ) {
	switch ( error ) {
	case LIGHT_PROFILE_OK:							return "no error";
	case LIGHT_PROFILE_ERROR_EMPTY:					return "the file is empty";
	case LIGHT_PROFILE_ERROR_TOO_LARGE:				return "the file is larger than 4 MiB";
	case LIGHT_PROFILE_ERROR_NOT_TEXT:				return "the file is not text";
	case LIGHT_PROFILE_ERROR_UNKNOWN_REVISION:		return "the file names an LM-63 revision other than 1986, 1991, 1995 or 2002";
	case LIGHT_PROFILE_ERROR_HEADER:				return "the file has no TILT line, or its label lines are too long or too many";
	case LIGHT_PROFILE_ERROR_TILT:					return "the lamp tilt table is malformed";
	case LIGHT_PROFILE_ERROR_TILT_FILE:				return "lamp tilt in a separate file is not supported";
	case LIGHT_PROFILE_ERROR_TRUNCATED:				return "the file ends before its data does";
	case LIGHT_PROFILE_ERROR_NUMBER:				return "a value is not a finite decimal number";
	case LIGHT_PROFILE_ERROR_LAMP_COUNT:			return "the lamp count is out of range";
	case LIGHT_PROFILE_ERROR_MULTIPLIER:			return "a multiplier or ballast factor is out of range";
	case LIGHT_PROFILE_ERROR_ANGLE_COUNT:			return "the number of angles is out of range";
	case LIGHT_PROFILE_ERROR_TYPE_A:				return "type A photometry is not supported, only type C";
	case LIGHT_PROFILE_ERROR_TYPE_B:				return "type B photometry is not supported, only type C";
	case LIGHT_PROFILE_ERROR_TYPE:					return "the photometric type is unknown";
	case LIGHT_PROFILE_ERROR_UNITS:					return "the units type is neither feet nor metres";
	case LIGHT_PROFILE_ERROR_VERTICAL_ANGLES:		return "the vertical angles are not ascending from 0 or 90 to 90 or 180";
	case LIGHT_PROFILE_ERROR_HORIZONTAL_ANGLES:		return "the horizontal angles are not ascending over a supported range";
	case LIGHT_PROFILE_ERROR_CANDELA:				return "a candela value is negative or out of range";
	case LIGHT_PROFILE_ERROR_DARK:					return "every candela value is zero";
	case LIGHT_PROFILE_ERROR_TRAILING_DATA:			return "the file has data after its last candela value";
	default:										return "unknown error";
	}
}

inline const char *LightProfile_RevisionString( const lightProfileRevision_t revision ) {
	switch ( revision ) {
	case LIGHT_PROFILE_REVISION_1986:	return "LM-63-1986";
	case LIGHT_PROFILE_REVISION_1991:	return "LM-63-1991";
	case LIGHT_PROFILE_REVISION_1995:	return "LM-63-1995";
	case LIGHT_PROFILE_REVISION_2002:	return "LM-63-2002";
	default:							return "unknown";
	}
}

inline const char *LightProfile_SymmetryString( const lightProfileSymmetry_t symmetry ) {
	switch ( symmetry ) {
	case LIGHT_PROFILE_SYMMETRY_ROTATIONAL:		return "rotational";
	case LIGHT_PROFILE_SYMMETRY_QUADRANT:		return "quadrant";
	case LIGHT_PROFILE_SYMMETRY_BILATERAL:		return "bilateral 0-180";
	case LIGHT_PROFILE_SYMMETRY_BILATERAL_90:	return "bilateral 90-270";
	case LIGHT_PROFILE_SYMMETRY_NONE:			return "none";
	default:									return "unknown";
	}
}

/*
================================================================================

	Text

================================================================================
*/

struct lightProfileText_t {
	const char *	data;
	size_t			length;
	size_t			offset;
};

inline bool LightProfile_IsSeparator( const char c ) {
	return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == ',';
}

inline void LightProfile_SkipSeparators( lightProfileText_t &text ) {
	while ( text.offset < text.length && LightProfile_IsSeparator( text.data[text.offset] ) ) {
		text.offset++;
	}
}

/*
==================
LightProfile_ReadLine

Lines end in LF, CR LF or CR.  False when the text is exhausted.
==================
*/
inline bool LightProfile_ReadLine( lightProfileText_t &text, const char *&line, size_t &lineLength ) {
	if ( text.offset >= text.length ) {
		return false;
	}
	line = text.data + text.offset;
	size_t end = text.offset;
	while ( end < text.length && text.data[end] != '\n' && text.data[end] != '\r' ) {
		end++;
	}
	lineLength = end - text.offset;
	if ( end < text.length ) {
		if ( text.data[end] == '\r' && end + 1 < text.length && text.data[end + 1] == '\n' ) {
			end++;
		}
		end++;
	}
	text.offset = end;
	return true;
}

/*
==================
LightProfile_ParseNumber

A decimal number of the form [+-]digits[.digits][e[+-]digits].  Written out
because strtod follows the locale and accepts hexadecimal, "nan" and "inf".
==================
*/
inline bool LightProfile_ParseNumber( const char *token, const size_t length, double &value ) {
	value = 0.0;
	if ( length == 0 || length > static_cast<size_t>( LIGHT_PROFILE_MAX_NUMBER_BYTES ) ) {
		return false;
	}
	size_t i = 0;
	bool negative = false;
	if ( token[i] == '+' || token[i] == '-' ) {
		negative = token[i] == '-';
		i++;
	}

	double mantissa = 0.0;
	int decimalExponent = 0;
	int digits = 0;
	for ( ; i < length && token[i] >= '0' && token[i] <= '9'; i++, digits++ ) {
		mantissa = mantissa * 10.0 + ( token[i] - '0' );
	}
	if ( i < length && token[i] == '.' ) {
		for ( i++; i < length && token[i] >= '0' && token[i] <= '9'; i++, digits++ ) {
			mantissa = mantissa * 10.0 + ( token[i] - '0' );
			decimalExponent--;
		}
	}
	if ( digits == 0 ) {
		return false;
	}
	if ( i < length && ( token[i] == 'e' || token[i] == 'E' ) ) {
		i++;
		bool exponentNegative = false;
		if ( i < length && ( token[i] == '+' || token[i] == '-' ) ) {
			exponentNegative = token[i] == '-';
			i++;
		}
		int exponent = 0;
		int exponentDigits = 0;
		for ( ; i < length && token[i] >= '0' && token[i] <= '9'; i++, exponentDigits++ ) {
			exponent = ( std::min )( exponent * 10 + ( token[i] - '0' ), 1000 );
		}
		if ( exponentDigits == 0 ) {
			return false;
		}
		decimalExponent += exponentNegative ? -exponent : exponent;
	}
	if ( i != length ) {
		return false;
	}
	// A division by a power of ten is exact to the last bit for the short
	// decimals these files hold, where a multiplication by its inverse is not.
	if ( mantissa != 0.0 ) {
		if ( decimalExponent < 0 ) {
			mantissa /= std::pow( 10.0, static_cast<double>( -decimalExponent ) );
		} else if ( decimalExponent > 0 ) {
			mantissa *= std::pow( 10.0, static_cast<double>( decimalExponent ) );
		}
	}
	if ( !std::isfinite( mantissa ) || mantissa > 1.0e30 ) {
		return false;
	}
	value = negative ? -mantissa : mantissa;
	return true;
}

inline lightProfileError_t LightProfile_ReadNumber( lightProfileText_t &text, double &value ) {
	LightProfile_SkipSeparators( text );
	if ( text.offset >= text.length ) {
		return LIGHT_PROFILE_ERROR_TRUNCATED;
	}
	const size_t start = text.offset;
	while ( text.offset < text.length && !LightProfile_IsSeparator( text.data[text.offset] ) ) {
		text.offset++;
	}
	return LightProfile_ParseNumber( text.data + start, text.offset - start, value )
		? LIGHT_PROFILE_OK : LIGHT_PROFILE_ERROR_NUMBER;
}

// Whole numbers may be written as reals; `outOfRange` names what was counted.
inline lightProfileError_t LightProfile_ReadCount( lightProfileText_t &text, const int minimum, const int maximum,
		const lightProfileError_t outOfRange, int &value ) {
	double number = 0.0;
	const lightProfileError_t error = LightProfile_ReadNumber( text, number );
	value = 0;
	if ( error != LIGHT_PROFILE_OK ) {
		return error;
	}
	if ( !( number >= minimum && number <= maximum ) || number != std::floor( number ) ) {
		return outOfRange;
	}
	value = static_cast<int>( number );
	return LIGHT_PROFILE_OK;
}

// `count` values need at least one digit each and a separator between them, so
// a count the rest of the file cannot hold is refused before memory is reserved.
inline bool LightProfile_TextCanHold( const lightProfileText_t &text, const size_t count ) {
	return count == 0 || text.length - text.offset >= count * 2 - 1;
}

inline bool LightProfile_LineStartsWith( const char *line, const size_t lineLength, const char *prefix ) {
	const size_t prefixLength = std::strlen( prefix );
	return lineLength >= prefixLength && std::memcmp( line, prefix, prefixLength ) == 0;
}

/*
==================
LightProfile_ReadRevision

The first line of every revision but 1986, which had none.  A first line that
only looks like an identification of another revision is refused by name rather
than read as a 1986 label.
==================
*/
inline bool LightProfile_ReadRevision( lightProfileText_t &text, lightProfileRevision_t &revision ) {
	const size_t start = text.offset;
	const char *line = NULL;
	size_t length = 0;
	revision = LIGHT_PROFILE_REVISION_1986;
	if ( !LightProfile_ReadLine( text, line, length ) ) {
		return true;
	}
	while ( length > 0 && ( line[length - 1] == ' ' || line[length - 1] == '\t' ) ) {
		length--;
	}
	static const struct {
		const char *			name;
		lightProfileRevision_t	revision;
	} known[] = {
		{ "IESNA91", LIGHT_PROFILE_REVISION_1991 },
		{ "IESNA:LM-63-1995", LIGHT_PROFILE_REVISION_1995 },
		{ "IESNA:LM-63-2002", LIGHT_PROFILE_REVISION_2002 },
	};
	for ( size_t i = 0; i < sizeof( known ) / sizeof( known[0] ); i++ ) {
		if ( length == std::strlen( known[i].name ) && std::memcmp( line, known[i].name, length ) == 0 ) {
			revision = known[i].revision;
			return true;
		}
	}
	if ( LightProfile_LineStartsWith( line, length, "IESNA" ) || LightProfile_LineStartsWith( line, length, "IES:" ) ) {
		return false;
	}
	text.offset = start;
	return true;
}

/*
==================
LightProfile_ReadTilt

Skips the label lines up to the TILT line and validates a tilt table that
follows it.  The table scales the lamp's output for a luminaire aimed away from
the position it was measured in; a profile is shown as it was measured, so the
factors are checked and not applied.
==================
*/
inline lightProfileError_t LightProfile_ReadTilt( lightProfileText_t &text, bool &included ) {
	included = false;
	const char *line = NULL;
	size_t length = 0;
	bool found = false;
	for ( int i = 0; i < LIGHT_PROFILE_MAX_HEADER_LINES && !found; i++ ) {
		if ( !LightProfile_ReadLine( text, line, length ) || length > static_cast<size_t>( LIGHT_PROFILE_MAX_HEADER_LINE_BYTES ) ) {
			return LIGHT_PROFILE_ERROR_HEADER;
		}
		found = LightProfile_LineStartsWith( line, length, "TILT=" );
	}
	if ( !found ) {
		return LIGHT_PROFILE_ERROR_HEADER;
	}
	line += 5;
	length -= 5;
	while ( length > 0 && ( line[length - 1] == ' ' || line[length - 1] == '\t' ) ) {
		length--;
	}
	while ( length > 0 && ( line[0] == ' ' || line[0] == '\t' ) ) {
		line++;
		length--;
	}
	if ( length == 4 && std::memcmp( line, "NONE", 4 ) == 0 ) {
		return LIGHT_PROFILE_OK;
	}
	if ( length == 0 ) {
		return LIGHT_PROFILE_ERROR_TILT;
	}
	if ( length != 7 || std::memcmp( line, "INCLUDE", 7 ) != 0 ) {
		return LIGHT_PROFILE_ERROR_TILT_FILE;
	}

	int geometry = 0;
	int count = 0;
	lightProfileError_t error = LightProfile_ReadCount( text, 1, 3, LIGHT_PROFILE_ERROR_TILT, geometry );
	if ( error != LIGHT_PROFILE_OK ) {
		return error;
	}
	error = LightProfile_ReadCount( text, 1, LIGHT_PROFILE_MAX_TILT_ANGLES, LIGHT_PROFILE_ERROR_TILT, count );
	if ( error != LIGHT_PROFILE_OK ) {
		return error;
	}
	double previous = -1.0;
	for ( int i = 0; i < count * 2; i++ ) {
		double value = 0.0;
		error = LightProfile_ReadNumber( text, value );
		if ( error != LIGHT_PROFILE_OK ) {
			return error;
		}
		const bool angle = i < count;
		if ( value < 0.0 || ( angle && ( value <= previous || value > 180.0 ) ) ) {
			return LIGHT_PROFILE_ERROR_TILT;
		}
		previous = value;
	}
	included = true;
	return LIGHT_PROFILE_OK;
}

inline lightProfileError_t LightProfile_ReadAngles( lightProfileText_t &text, const int count,
		const lightProfileError_t invalid, std::vector<double> &angles ) {
	angles.reserve( static_cast<size_t>( count ) );
	for ( int i = 0; i < count; i++ ) {
		double angle = 0.0;
		const lightProfileError_t error = LightProfile_ReadNumber( text, angle );
		if ( error != LIGHT_PROFILE_OK ) {
			return error;
		}
		if ( angle < 0.0 || angle > 360.0 || ( i > 0 && !( angle > angles.back() ) ) ) {
			return invalid;
		}
		angles.push_back( angle );
	}
	return LIGHT_PROFILE_OK;
}

inline bool LightProfile_SameAngle( const double a, const double b ) {
	return std::fabs( a - b ) <= LIGHT_PROFILE_ANGLE_EPSILON;
}

/*
==================
LightProfile_FindSymmetry

The range of the horizontal angles says which part of the turn was measured.
==================
*/
inline bool LightProfile_FindSymmetry( const std::vector<double> &horizontal, lightProfileSymmetry_t &symmetry ) {
	symmetry = LIGHT_PROFILE_SYMMETRY_NONE;
	const double first = horizontal.front();
	const double last = horizontal.back();
	if ( horizontal.size() == 1 ) {
		symmetry = LIGHT_PROFILE_SYMMETRY_ROTATIONAL;
		return LightProfile_SameAngle( first, 0.0 );
	}
	if ( LightProfile_SameAngle( first, 90.0 ) && LightProfile_SameAngle( last, 270.0 ) ) {
		symmetry = LIGHT_PROFILE_SYMMETRY_BILATERAL_90;
		return true;
	}
	if ( !LightProfile_SameAngle( first, 0.0 ) ) {
		return false;
	}
	if ( LightProfile_SameAngle( last, 90.0 ) ) {
		symmetry = LIGHT_PROFILE_SYMMETRY_QUADRANT;
		return true;
	}
	if ( LightProfile_SameAngle( last, 180.0 ) ) {
		symmetry = LIGHT_PROFILE_SYMMETRY_BILATERAL;
		return true;
	}
	return last > 180.0;
}

inline void LightProfile_Clear( lightProfile_t &profile ) {
	profile.revision = LIGHT_PROFILE_REVISION_1986;
	profile.symmetry = LIGHT_PROFILE_SYMMETRY_ROTATIONAL;
	profile.tiltIncluded = false;
	profile.lampCount = 0;
	profile.lumensPerLamp = 0.0;
	profile.candelaScale = 1.0;
	profile.widthMeters = 0.0;
	profile.lengthMeters = 0.0;
	profile.heightMeters = 0.0;
	profile.inputWatts = 0.0;
	profile.maxCandela = 0.0;
	profile.vertical.clear();
	profile.horizontal.clear();
	profile.candela.clear();
}

inline lightProfileError_t LightProfile_ParseInto( const char *data, const size_t length, lightProfile_t &profile ) {
	if ( data == NULL || length == 0 ) {
		return LIGHT_PROFILE_ERROR_EMPTY;
	}
	if ( length > static_cast<size_t>( LIGHT_PROFILE_MAX_FILE_BYTES ) ) {
		return LIGHT_PROFILE_ERROR_TOO_LARGE;
	}

	lightProfileText_t text;
	text.data = data;
	text.length = length;
	text.offset = 0;
	// Files written under DOS may end in Ctrl-Z.
	if ( text.data[text.length - 1] == '\x1a' ) {
		text.length--;
	}
	if ( std::memchr( text.data, '\0', text.length ) != NULL ) {
		return LIGHT_PROFILE_ERROR_NOT_TEXT;
	}

	if ( !LightProfile_ReadRevision( text, profile.revision ) ) {
		return LIGHT_PROFILE_ERROR_UNKNOWN_REVISION;
	}
	lightProfileError_t error = LightProfile_ReadTilt( text, profile.tiltIncluded );
	if ( error != LIGHT_PROFILE_OK ) {
		return error;
	}

	double multiplier = 0.0;
	int verticalCount = 0;
	int horizontalCount = 0;
	int photometricType = 0;
	int units = 0;
	double dimensions[3] = { 0.0, 0.0, 0.0 };
	double ballastFactor = 0.0;
	double ballastLampFactor = 0.0;
	if ( ( error = LightProfile_ReadCount( text, 1, LIGHT_PROFILE_MAX_LAMPS, LIGHT_PROFILE_ERROR_LAMP_COUNT, profile.lampCount ) ) != LIGHT_PROFILE_OK
			|| ( error = LightProfile_ReadNumber( text, profile.lumensPerLamp ) ) != LIGHT_PROFILE_OK
			|| ( error = LightProfile_ReadNumber( text, multiplier ) ) != LIGHT_PROFILE_OK
			|| ( error = LightProfile_ReadCount( text, 2, LIGHT_PROFILE_MAX_VERTICAL_ANGLES, LIGHT_PROFILE_ERROR_ANGLE_COUNT, verticalCount ) ) != LIGHT_PROFILE_OK
			|| ( error = LightProfile_ReadCount( text, 1, LIGHT_PROFILE_MAX_HORIZONTAL_ANGLES, LIGHT_PROFILE_ERROR_ANGLE_COUNT, horizontalCount ) ) != LIGHT_PROFILE_OK
			|| ( error = LightProfile_ReadCount( text, 1, 3, LIGHT_PROFILE_ERROR_TYPE, photometricType ) ) != LIGHT_PROFILE_OK ) {
		return error;
	}
	if ( photometricType != 1 ) {
		return photometricType == 2 ? LIGHT_PROFILE_ERROR_TYPE_B : LIGHT_PROFILE_ERROR_TYPE_A;
	}
	if ( ( error = LightProfile_ReadCount( text, 1, 2, LIGHT_PROFILE_ERROR_UNITS, units ) ) != LIGHT_PROFILE_OK
			|| ( error = LightProfile_ReadNumber( text, dimensions[0] ) ) != LIGHT_PROFILE_OK
			|| ( error = LightProfile_ReadNumber( text, dimensions[1] ) ) != LIGHT_PROFILE_OK
			|| ( error = LightProfile_ReadNumber( text, dimensions[2] ) ) != LIGHT_PROFILE_OK
			|| ( error = LightProfile_ReadNumber( text, ballastFactor ) ) != LIGHT_PROFILE_OK
			|| ( error = LightProfile_ReadNumber( text, ballastLampFactor ) ) != LIGHT_PROFILE_OK
			|| ( error = LightProfile_ReadNumber( text, profile.inputWatts ) ) != LIGHT_PROFILE_OK ) {
		return error;
	}
	// From 1995 on the second factor is reserved and says nothing.
	if ( profile.revision == LIGHT_PROFILE_REVISION_1995 || profile.revision == LIGHT_PROFILE_REVISION_2002 ) {
		ballastLampFactor = 1.0;
	}
	profile.candelaScale = multiplier * ballastFactor * ballastLampFactor;
	if ( !( multiplier > 0.0 && ballastFactor > 0.0 && ballastLampFactor > 0.0 )
			|| !( profile.candelaScale > 0.0 && profile.candelaScale <= LIGHT_PROFILE_MAX_CANDELA ) ) {
		return LIGHT_PROFILE_ERROR_MULTIPLIER;
	}
	const double metersPerUnit = units == 1 ? 0.3048 : 1.0;
	profile.widthMeters = dimensions[0] * metersPerUnit;
	profile.lengthMeters = dimensions[1] * metersPerUnit;
	profile.heightMeters = dimensions[2] * metersPerUnit;

	const size_t valueCount = static_cast<size_t>( verticalCount ) * static_cast<size_t>( horizontalCount );
	if ( valueCount > static_cast<size_t>( LIGHT_PROFILE_MAX_CANDELA_VALUES ) ) {
		return LIGHT_PROFILE_ERROR_ANGLE_COUNT;
	}
	LightProfile_SkipSeparators( text );
	if ( !LightProfile_TextCanHold( text, valueCount + static_cast<size_t>( verticalCount ) + static_cast<size_t>( horizontalCount ) ) ) {
		return LIGHT_PROFILE_ERROR_TRUNCATED;
	}

	if ( ( error = LightProfile_ReadAngles( text, verticalCount, LIGHT_PROFILE_ERROR_VERTICAL_ANGLES, profile.vertical ) ) != LIGHT_PROFILE_OK ) {
		return error;
	}
	const double firstVertical = profile.vertical.front();
	const double lastVertical = profile.vertical.back();
	if ( !( LightProfile_SameAngle( firstVertical, 0.0 ) || LightProfile_SameAngle( firstVertical, 90.0 ) )
			|| !( LightProfile_SameAngle( lastVertical, 90.0 ) || LightProfile_SameAngle( lastVertical, 180.0 ) ) ) {
		return LIGHT_PROFILE_ERROR_VERTICAL_ANGLES;
	}
	if ( ( error = LightProfile_ReadAngles( text, horizontalCount, LIGHT_PROFILE_ERROR_HORIZONTAL_ANGLES, profile.horizontal ) ) != LIGHT_PROFILE_OK ) {
		return error;
	}
	if ( !LightProfile_FindSymmetry( profile.horizontal, profile.symmetry ) ) {
		return LIGHT_PROFILE_ERROR_HORIZONTAL_ANGLES;
	}

	profile.candela.reserve( valueCount );
	for ( size_t i = 0; i < valueCount; i++ ) {
		double candela = 0.0;
		if ( ( error = LightProfile_ReadNumber( text, candela ) ) != LIGHT_PROFILE_OK ) {
			return error;
		}
		candela *= profile.candelaScale;
		if ( !( candela >= 0.0 && candela <= LIGHT_PROFILE_MAX_CANDELA ) ) {
			return LIGHT_PROFILE_ERROR_CANDELA;
		}
		profile.maxCandela = ( std::max )( profile.maxCandela, candela );
		profile.candela.push_back( candela );
	}
	LightProfile_SkipSeparators( text );
	if ( text.offset != text.length ) {
		return LIGHT_PROFILE_ERROR_TRAILING_DATA;
	}
	// The peak scales the image, so one too small to divide by is no light.
	return profile.maxCandela > 1.0e-9 ? LIGHT_PROFILE_OK : LIGHT_PROFILE_ERROR_DARK;
}

/*
==================
LightProfile_Parse

`profile` is whole on LIGHT_PROFILE_OK and empty on any error.
==================
*/
inline lightProfileError_t LightProfile_Parse( const char *data, const size_t length, lightProfile_t &profile ) {
	LightProfile_Clear( profile );
	const lightProfileError_t error = LightProfile_ParseInto( data, length, profile );
	if ( error != LIGHT_PROFILE_OK ) {
		LightProfile_Clear( profile );
	}
	return error;
}

/*
================================================================================

	Sampling

================================================================================
*/

/*
==================
LightProfile_FoldHorizontal

Any horizontal angle in degrees as the angle of the measured part of the turn
that holds the same candela.
==================
*/
inline double LightProfile_FoldHorizontal( const lightProfileSymmetry_t symmetry, const double degrees ) {
	double angle = std::fmod( degrees, 360.0 );
	if ( angle < 0.0 ) {
		angle += 360.0;
	}
	switch ( symmetry ) {
	case LIGHT_PROFILE_SYMMETRY_ROTATIONAL:
		return 0.0;
	case LIGHT_PROFILE_SYMMETRY_QUADRANT:
		angle = angle > 180.0 ? 360.0 - angle : angle;
		return angle > 90.0 ? 180.0 - angle : angle;
	case LIGHT_PROFILE_SYMMETRY_BILATERAL:
		return angle > 180.0 ? 360.0 - angle : angle;
	case LIGHT_PROFILE_SYMMETRY_BILATERAL_90:
		return angle < 90.0 ? 180.0 - angle : ( angle > 270.0 ? 540.0 - angle : angle );
	default:
		return angle;
	}
}

// The first of the two entries around `value`, and how far between them it is.
inline int LightProfile_FindSpan( const std::vector<double> &angles, const double value, double &fraction ) {
	const int count = static_cast<int>( angles.size() );
	const int upper = static_cast<int>( std::upper_bound( angles.begin(), angles.end(), value ) - angles.begin() );
	const int first = ( std::max )( 0, ( std::min )( upper - 1, count - 2 ) );
	const double span = angles[first + 1] - angles[first];
	fraction = ( std::max )( 0.0, ( std::min )( 1.0, ( value - angles[first] ) / span ) );
	return first;
}

/*
==================
LightProfile_Candela

Bilinear in angle.  A luminaire emits nothing where it was not measured.
==================
*/
inline double LightProfile_Candela( const lightProfile_t &profile, const double verticalDegrees, const double horizontalDegrees ) {
	if ( verticalDegrees < profile.vertical.front() - LIGHT_PROFILE_ANGLE_EPSILON
			|| verticalDegrees > profile.vertical.back() + LIGHT_PROFILE_ANGLE_EPSILON ) {
		return 0.0;
	}
	const size_t rowLength = profile.vertical.size();
	double verticalFraction = 0.0;
	const size_t row = static_cast<size_t>( LightProfile_FindSpan( profile.vertical, verticalDegrees, verticalFraction ) );

	size_t column = 0;
	size_t nextColumn = 0;
	double horizontalFraction = 0.0;
	if ( profile.horizontal.size() > 1 ) {
		const double angle = LightProfile_FoldHorizontal( profile.symmetry, horizontalDegrees );
		if ( angle > profile.horizontal.back() ) {
			// A full turn written without its closing 360 column.
			column = profile.horizontal.size() - 1;
			const double span = 360.0 - profile.horizontal.back();
			horizontalFraction = span > 0.0 ? ( std::min )( 1.0, ( angle - profile.horizontal.back() ) / span ) : 0.0;
		} else {
			column = static_cast<size_t>( LightProfile_FindSpan( profile.horizontal, angle, horizontalFraction ) );
			nextColumn = column + 1;
		}
	}
	const double *a = &profile.candela[column * rowLength + row];
	const double *b = &profile.candela[nextColumn * rowLength + row];
	const double low = a[0] + ( a[1] - a[0] ) * verticalFraction;
	const double high = b[0] + ( b[1] - b[0] ) * verticalFraction;
	return low + ( high - low ) * horizontalFraction;
}

/*
================================================================================

	Images

================================================================================
*/

inline double LightProfile_Dot( const double a[3], const double b[3] ) {
	return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

inline void LightProfile_Cross( const double a[3], const double b[3], double out[3] ) {
	out[0] = a[1] * b[2] - a[2] * b[1];
	out[1] = a[2] * b[0] - a[0] * b[2];
	out[2] = a[0] * b[1] - a[1] * b[0];
}

inline bool LightProfile_Normalize( double v[3] ) {
	const double length = std::sqrt( LightProfile_Dot( v, v ) );
	if ( !std::isfinite( length ) || length < 1.0e-12 ) {
		return false;
	}
	v[0] /= length;
	v[1] /= length;
	v[2] /= length;
	return true;
}

/*
==================
LightProfile_FrameFromAxes

`nadir` is where the luminaire points; horizontal angle 0 is `reference` made
perpendicular to it.  Seen from behind the luminaire the horizontal angle grows
counterclockwise, as LM-63 has it.  False when the two are parallel.
==================
*/
inline bool LightProfile_FrameFromAxes( const double nadir[3], const double reference[3], lightProfileFrame_t &frame ) {
	std::memcpy( frame.nadir, nadir, sizeof( frame.nadir ) );
	if ( !LightProfile_Normalize( frame.nadir ) ) {
		return false;
	}
	std::memcpy( frame.c0, reference, sizeof( frame.c0 ) );
	if ( !LightProfile_Normalize( frame.c0 ) ) {
		return false;
	}
	const double along = LightProfile_Dot( frame.c0, frame.nadir );
	for ( int i = 0; i < 3; i++ ) {
		frame.c0[i] -= along * frame.nadir[i];
	}
	if ( LightProfile_Dot( frame.c0, frame.c0 ) < 1.0e-8 || !LightProfile_Normalize( frame.c0 ) ) {
		return false;
	}
	LightProfile_Cross( frame.c0, frame.nadir, frame.c90 );
	return true;
}

inline double LightProfile_CandelaInDirection( const lightProfile_t &profile, const lightProfileFrame_t &frame,
		const double rotateDegrees, const double direction[3] ) {
	const double x = LightProfile_Dot( direction, frame.c0 );
	const double y = LightProfile_Dot( direction, frame.c90 );
	const double z = LightProfile_Dot( direction, frame.nadir );
	const double radial = std::sqrt( x * x + y * y );
	const double vertical = std::atan2( radial, z ) * ( 180.0 / LIGHT_PROFILE_PI );
	// Straight down and straight up have no horizontal angle; plane 0 speaks for them.
	const double horizontal = radial > 0.0 ? std::atan2( y, x ) * ( 180.0 / LIGHT_PROFILE_PI ) - rotateDegrees : 0.0;
	return LightProfile_Candela( profile, vertical, horizontal );
}

inline void LightProfile_StoreTexel( const double value, unsigned char *texel ) {
	const double scaled = value * 255.0 + 0.5;
	const unsigned char level = scaled >= 255.0 ? 255 : ( scaled > 0.0 ? static_cast<unsigned char>( scaled ) : 0 );
	texel[0] = level;
	texel[1] = level;
	texel[2] = level;
	texel[3] = 255;
}

/*
==================
LightProfile_ImageScale

What a candela value is multiplied by to become a light image value.  The
brightest direction gives `intensity`; with `referenceCandela` that many candela
do, so lights that share a reference keep their relative output.
==================
*/
inline double LightProfile_ImageScale( const lightProfile_t &profile, const double intensity, const double referenceCandela ) {
	return intensity / ( referenceCandela > 0.0 ? referenceCandela : profile.maxCandela );
}

/*
==================
LightProfile_ProjectionRays

A projected light addresses its image with s = S.p / Q.p and t = T.p / Q.p, and
its three planes meet at the light's origin.  The direction seen by an image
coordinate is therefore rays[0] + s * rays[1] + t * rays[2].  False for a light
whose planes enclose nothing.
==================
*/
inline bool LightProfile_ProjectionRays( const double planeS[3], const double planeT[3], const double planeQ[3], double rays[3][3] ) {
	LightProfile_Cross( planeS, planeT, rays[0] );
	LightProfile_Cross( planeT, planeQ, rays[1] );
	LightProfile_Cross( planeQ, planeS, rays[2] );
	const double determinant = LightProfile_Dot( rays[0], planeQ );
	const double magnitude = std::sqrt( LightProfile_Dot( planeS, planeS ) * LightProfile_Dot( planeT, planeT )
		* LightProfile_Dot( planeQ, planeQ ) );
	if ( !std::isfinite( determinant ) || !std::isfinite( magnitude ) || magnitude <= 0.0
			|| std::fabs( determinant ) <= magnitude * 1.0e-9 ) {
		return false;
	}
	// Scaled so that every ray lies on the Q = 1 plane in front of the light.
	for ( int i = 0; i < 3; i++ ) {
		for ( int j = 0; j < 3; j++ ) {
			rays[i][j] /= determinant;
		}
	}
	return true;
}

/*
==================
LightProfile_BakeProjection

The image of a projected light: texel centres at ( i + 0.5 ) / size.
==================
*/
inline void LightProfile_BakeProjection( const lightProfile_t &profile, const lightProfileFrame_t &frame, const double rays[3][3],
		const double rotateDegrees, const double scale, const int size, unsigned char *rgba ) {
	for ( int j = 0; j < size; j++ ) {
		const double t = ( j + 0.5 ) / size;
		for ( int i = 0; i < size; i++ ) {
			const double s = ( i + 0.5 ) / size;
			double direction[3];
			for ( int k = 0; k < 3; k++ ) {
				direction[k] = rays[0][k] + s * rays[1][k] + t * rays[2][k];
			}
			LightProfile_StoreTexel( LightProfile_CandelaInDirection( profile, frame, rotateDegrees, direction ) * scale,
				rgba + ( static_cast<size_t>( j ) * size + i ) * 4 );
		}
	}
}

/*
==================
LightProfile_BakePoint

The image of a point light.  Columns run once around the light from -180 to 180
degrees and rows from the nadir to the zenith, with the first and last texel
centres exactly on those ends, so a clamped bilinear lookup needs no wrap.

The angles are those of the light's unit box, where a lookup has them for free;
`radii` turn them into directions in light space.
==================
*/
inline void LightProfile_BakePoint( const lightProfile_t &profile, const lightProfileFrame_t &frame, const double radii[3],
		const double rotateDegrees, const double scale, const int size, unsigned char *rgba ) {
	for ( int j = 0; j < size; j++ ) {
		const double vertical = LIGHT_PROFILE_PI * j / ( size - 1 );
		// The ends are exact: sin( pi ) is not zero in floating point.
		const double radial = ( j == 0 || j == size - 1 ) ? 0.0 : std::sin( vertical );
		const double down = j == 0 ? 1.0 : ( j == size - 1 ? -1.0 : std::cos( vertical ) );
		for ( int i = 0; i < size; i++ ) {
			const double horizontal = LIGHT_PROFILE_PI * ( 2.0 * i / ( size - 1 ) - 1.0 );
			const double direction[3] = {
				radial * std::cos( horizontal ) * radii[0],
				( i == 0 || i == size - 1 ) ? 0.0 : radial * std::sin( horizontal ) * radii[1],
				-down * radii[2]
			};
			LightProfile_StoreTexel( LightProfile_CandelaInDirection( profile, frame, rotateDegrees, direction ) * scale,
				rgba + ( static_cast<size_t>( j ) * size + i ) * 4 );
		}
	}
}

/*
==================
LightProfile_PolarWire

The light distribution as line segments about the light, `emit( from, to )`:
meridians in `planes` horizontal directions and a ring at every sixth of their
`steps` from the nadir to the zenith.  A point is as far out as its direction is
bright, 1 for the brightest.
==================
*/
template< typename Emit >
inline void LightProfile_PolarWire( const lightProfile_t &profile, const lightProfileFrame_t &frame, const double rotateDegrees,
		const int planes, const int steps, Emit emit ) {
	const double scale = profile.maxCandela > 0.0 ? 1.0 / profile.maxCandela : 0.0;
	const auto point = [&]( const int plane, const int step, double out[3] ) {
		const double vertical = LIGHT_PROFILE_PI * step / steps;
		const double horizontal = 2.0 * LIGHT_PROFILE_PI * plane / planes;
		const double radial = ( step == 0 || step == steps ) ? 0.0 : std::sin( vertical );
		for ( int i = 0; i < 3; i++ ) {
			out[i] = std::cos( vertical ) * frame.nadir[i]
				+ radial * ( std::cos( horizontal ) * frame.c0[i] + std::sin( horizontal ) * frame.c90[i] );
		}
		const double length = LightProfile_CandelaInDirection( profile, frame, rotateDegrees, out ) * scale;
		for ( int i = 0; i < 3; i++ ) {
			out[i] *= length;
		}
	};
	const int ringSteps = steps >= 6 ? steps / 6 : 1;
	double from[3];
	double to[3];
	for ( int plane = 0; plane < planes; plane++ ) {
		point( plane, 0, from );
		for ( int step = 1; step <= steps; step++ ) {
			point( plane, step, to );
			emit( from, to );
			std::memcpy( from, to, sizeof( from ) );
		}
		for ( int step = ringSteps; step < steps; step += ringSteps ) {
			double beside[3];
			point( plane, step, to );
			point( plane + 1, step, beside );
			emit( to, beside );
		}
	}
}

/*
==================
LightProfile_PointImageUV

Where a point light's image holds a position in the light's unit box, x, y and z
each from -1 to 1.  The shaders of both renderers repeat these lines.
==================
*/
inline void LightProfile_PointImageUV( const double box[3], const int size, double uv[2] ) {
	const double horizontal = ( box[0] != 0.0 || box[1] != 0.0 ) ? std::atan2( box[1], box[0] ) / LIGHT_PROFILE_PI : 0.0;
	const double vertical = std::atan2( std::sqrt( box[0] * box[0] + box[1] * box[1] ), -box[2] ) / LIGHT_PROFILE_PI;
	const double span = ( size - 1.0 ) / size;
	uv[0] = ( horizontal * 0.5 + 0.5 ) * span + 0.5 / size;
	uv[1] = vertical * span + 0.5 / size;
}

/*
==================
LightProfile_HashBytes

FNV-1a, to tell the contents of two files apart.
==================
*/
inline uint64_t LightProfile_HashBytes( const void *data, const size_t length, uint64_t hash = 14695981039346656037ull ) {
	const unsigned char *bytes = static_cast<const unsigned char *>( data );
	for ( size_t i = 0; i < length; i++ ) {
		hash = ( hash ^ bytes[i] ) * 1099511628211ull;
	}
	return hash;
}

/*
==================
LightProfile_QuantizeShape

Shapes that differ only by rounding share one image.  The largest component is
brought to 1 first, since only the ratios decide a direction.
==================
*/
inline bool LightProfile_QuantizeShape( const double *values, const int count, int32_t *quantized ) {
	double largest = 0.0;
	for ( int i = 0; i < count; i++ ) {
		if ( !std::isfinite( values[i] ) ) {
			return false;
		}
		largest = ( std::max )( largest, std::fabs( values[i] ) );
	}
	if ( largest <= 0.0 ) {
		return false;
	}
	for ( int i = 0; i < count; i++ ) {
		quantized[i] = static_cast<int32_t>( std::floor( values[i] / largest * 65536.0 + 0.5 ) );
	}
	return true;
}

} // namespace openq4

#endif /* !OPENQ4_LIGHT_PROFILE_CORE_H */
