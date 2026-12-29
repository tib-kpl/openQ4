// Copyright (C) 2026 DarkMatter Productions
#ifndef OPENQ4_AUTO_PBR_CORE_H
#define OPENQ4_AUTO_PBR_CORE_H

#include "AutoPBRShading.h"

#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

// idlib's Str.h maps snprintf to a compile error for portability; this header
// formats into fixed buffers with the C library directly.
#pragma push_macro( "snprintf" )
#undef snprintf

// Automatic PBR for classic materials: which materials may take it, the rule
// table that gives them values, and the names of drop-in sidecar maps. No
// renderer state lives here, so the native test runs all of it.
namespace openq4 {
namespace autopbr {

// A rule file is untrusted input: every size below is a hard limit, and a file
// that passes one is refused as a whole.
static const size_t	MAX_TABLE_BYTES = 64 * 1024;
static const int	MAX_RULES = 512;			// in one table
static const int	MAX_LIVE_RULES = 128;		// set from the console
static const int	MAX_PATTERNS = 16;			// of one kind in one rule
static const int	MAX_PATTERN_LENGTH = 127;
static const int	MAX_STEM_LENGTH = 200;
static const int	MAX_IMAGE_PROGRAM_LENGTH = 255;	// what the image manager takes as a name; longer is a fatal error there
static const int	TABLE_VERSION = 1;

/*
===============================================================================

Eligibility

===============================================================================
*/

// What the parser saw. Everything is a plain fact; Eligible decides.
struct Traits {
	int		bumpStages = 0;
	int		diffuseStages = 0;
	int		specularStages = 0;
	int		glowStages = 0;				// ambient stages that add light over the lit surface
	bool	authoredPBR = false;
	bool	defaulted = false;
	bool	customProgram = false;		// any vertex, fragment or GLSL program stage
	bool	gui = false;
	bool	translucent = false;
	bool	perforated = false;
	bool	diffuseAlphaTest = false;	// the diffuse stage carries the alpha test
	bool	otherAlphaTest = false;		// another stage does
	bool	specialSort = false;		// not in the opaque sort: decals, sky, subviews, post effects
	bool	sky = false;
	bool	polygonOffset = false;
	bool	deform = false;
	bool	needsSceneCapture = false;
	bool	dynamicImage = false;		// a cinematic or render-target image on any stage
	bool	fullbright = false;			// an ambient stage that replaces the lit result
	bool	vertexColor = false;		// on an interaction stage
	bool	generatedTexCoords = false;	// on any stage; a reflection stage is its author's own environment
	bool	textureMatrix = false;		// on an interaction stage
	bool	conditional = false;		// an interaction stage that can be switched off
	bool	missingImage = false;		// an interaction stage without a usable image
	bool	twoSided = false;
};

enum Decline {
	DECLINE_NONE = 0,
	DECLINE_AUTHORED_PBR,
	DECLINE_DEFAULTED,
	DECLINE_UNLIT,
	DECLINE_CUSTOM_PROGRAM,
	DECLINE_GUI,
	DECLINE_SKY,
	DECLINE_TRANSLUCENT,
	DECLINE_SORT,
	DECLINE_POLYGON_OFFSET,
	DECLINE_DEFORM,
	DECLINE_SCENE_CAPTURE,
	DECLINE_DYNAMIC_IMAGE,
	DECLINE_FULLBRIGHT,
	DECLINE_STAGES,
	DECLINE_VERTEX_COLOR,
	DECLINE_TEXGEN,
	DECLINE_TEXTURE_MATRIX,
	DECLINE_CONDITIONAL,
	DECLINE_ALPHA_TEST,
	DECLINE_MISSING_IMAGE,
	DECLINE_RULE_OFF,
	DECLINE_NO_RULE,
	DECLINE_LIMITS,
	DECLINE_COUNT
};

static inline const char *DeclineName( int reason ) {
	static const char *const names[DECLINE_COUNT] = {
		"none", "authored-pbr", "defaulted", "unlit", "custom-program", "gui", "sky", "translucent",
		"special-sort", "polygon-offset", "deform", "scene-capture", "dynamic-image", "fullbright",
		"stage-layout", "vertex-color", "texgen", "texture-matrix", "conditional-stage", "alpha-test",
		"missing-image", "rule-off", "no-rule", "material-limits"
	};
	return reason >= 0 && reason < DECLINE_COUNT ? names[reason] : "unknown";
}

// Only a plain lit surface qualifies: exactly one bump and one diffuse stage
// and at most one specular stage, all unconditional and untransformed, on
// opaque or alpha-tested geometry. Whatever a material adds on top of that has
// a look its author built from the classic stages, and it keeps them. Additive
// glow stages are the exception: they draw after the lighting either way.
static inline Decline Eligible( const Traits &traits ) {
	if ( traits.authoredPBR ) { return DECLINE_AUTHORED_PBR; }
	if ( traits.defaulted ) { return DECLINE_DEFAULTED; }
	if ( traits.bumpStages + traits.diffuseStages + traits.specularStages == 0 ) { return DECLINE_UNLIT; }
	if ( traits.customProgram ) { return DECLINE_CUSTOM_PROGRAM; }
	if ( traits.gui ) { return DECLINE_GUI; }
	if ( traits.sky ) { return DECLINE_SKY; }
	if ( traits.translucent ) { return DECLINE_TRANSLUCENT; }
	if ( traits.needsSceneCapture ) { return DECLINE_SCENE_CAPTURE; }
	if ( traits.specialSort ) { return DECLINE_SORT; }
	if ( traits.polygonOffset ) { return DECLINE_POLYGON_OFFSET; }
	if ( traits.deform ) { return DECLINE_DEFORM; }
	if ( traits.dynamicImage ) { return DECLINE_DYNAMIC_IMAGE; }
	if ( traits.fullbright ) { return DECLINE_FULLBRIGHT; }
	if ( traits.bumpStages != 1 || traits.diffuseStages != 1 || traits.specularStages > 1 ) { return DECLINE_STAGES; }
	if ( traits.vertexColor ) { return DECLINE_VERTEX_COLOR; }
	if ( traits.generatedTexCoords ) { return DECLINE_TEXGEN; }
	if ( traits.textureMatrix ) { return DECLINE_TEXTURE_MATRIX; }
	if ( traits.conditional ) { return DECLINE_CONDITIONAL; }
	if ( traits.otherAlphaTest || traits.perforated != traits.diffuseAlphaTest ) { return DECLINE_ALPHA_TEST; }
	if ( traits.missingImage ) { return DECLINE_MISSING_IMAGE; }
	return DECLINE_NONE;
}

/*
===============================================================================

Rules

===============================================================================
*/

enum StageProperty {
	STAGE_OPAQUE		= 1 << 0,
	STAGE_PERFORATED	= 1 << 1,
	STAGE_SPECULAR		= 1 << 2,
	STAGE_NO_SPECULAR	= 1 << 3,
	STAGE_GLOW			= 1 << 4,
	STAGE_TWO_SIDED		= 1 << 5
};

struct StagePropertyName {
	const char *	name;
	unsigned int	bit;
};
static const StagePropertyName STAGE_PROPERTY_NAMES[] = {
	{ "opaque", STAGE_OPAQUE }, { "perforated", STAGE_PERFORATED }, { "specular", STAGE_SPECULAR },
	{ "nospecular", STAGE_NO_SPECULAR }, { "glow", STAGE_GLOW }, { "twosided", STAGE_TWO_SIDED }
};
static const int NUM_STAGE_PROPERTIES = (int)( sizeof( STAGE_PROPERTY_NAMES ) / sizeof( STAGE_PROPERTY_NAMES[0] ) );

static inline unsigned int StageProperties( const Traits &traits ) {
	return ( traits.perforated ? STAGE_PERFORATED : STAGE_OPAQUE )
		| ( traits.specularStages > 0 ? STAGE_SPECULAR : STAGE_NO_SPECULAR )
		| ( traits.glowStages > 0 ? STAGE_GLOW : 0u )
		| ( traits.twoSided ? STAGE_TWO_SIDED : 0u );
}

struct Values {
	float	roughness = 0.6f;
	float	metalness = 0.0f;
	float	reflection = 0.5f;
};

enum ValueBit {
	VALUE_ROUGHNESS		= 1 << 0,
	VALUE_METALNESS		= 1 << 1,
	VALUE_REFLECTION	= 1 << 2,
	VALUE_ALL			= VALUE_ROUGHNESS | VALUE_METALNESS | VALUE_REFLECTION
};

struct Rule {
	std::vector<std::string>	names;		// material name patterns, any of them
	std::vector<std::string>	types;		// material type patterns, any of them
	std::vector<std::string>	surfaces;	// surface type patterns, any of them
	unsigned int				stages = 0;	// StageProperty bits, all of them
	bool						off = false;
	unsigned int				valueMask = 0;
	Values						values;
	int							line = 0;
};

struct Table {
	bool				replaceDefaults = false;
	std::vector<Rule>	rules;
};

struct ParseError {
	int		line = 0;
	char	message[192] = { 0 };
};

struct Query {
	const char *	name = "";
	const char *	type = "";
	const char *	surface = "";
	unsigned int	stages = 0;
};

static inline char FoldChar( char c ) {
	if ( c >= 'A' && c <= 'Z' ) { return (char)( c - 'A' + 'a' ); }
	return c == '\\' ? '/' : c;
}

static inline bool EqualFolded( const char *a, const char *b ) {
	while ( *a != '\0' && FoldChar( *a ) == FoldChar( *b ) ) { ++a; ++b; }
	return FoldChar( *a ) == FoldChar( *b );
}

// '*' matches any run of characters, slashes included, and '?' exactly one.
// Letter case and the slash direction do not matter. Only the last '*' ever
// backtracks, so the cost is bounded by pattern length times text length.
static inline bool GlobMatch( const char *pattern, const char *text ) {
	if ( pattern == NULL || text == NULL ) { return false; }
	const char *star = NULL, *resume = NULL;
	while ( *text != '\0' ) {
		if ( *pattern == '*' ) {
			star = ++pattern;
			resume = text;
		} else if ( *pattern != '\0' && ( *pattern == '?' || FoldChar( *pattern ) == FoldChar( *text ) ) ) {
			++pattern;
			++text;
		} else if ( star != NULL ) {
			pattern = star;
			text = ++resume;
		} else {
			return false;
		}
	}
	while ( *pattern == '*' ) { ++pattern; }
	return *pattern == '\0';
}

static inline bool AnyMatch( const std::vector<std::string> &patterns, const char *text ) {
	if ( patterns.empty() ) { return true; }
	for ( const std::string &pattern : patterns ) {
		if ( GlobMatch( pattern.c_str(), text ) ) { return true; }
	}
	return false;
}

static inline bool RuleMatches( const Rule &rule, const Query &query ) {
	return ( query.stages & rule.stages ) == rule.stages
		&& AnyMatch( rule.types, query.type != NULL ? query.type : "" )
		&& AnyMatch( rule.surfaces, query.surface != NULL ? query.surface : "" )
		&& AnyMatch( rule.names, query.name != NULL ? query.name : "" );
}

static inline bool SameSelector( const Rule &a, const Rule &b ) {
	const auto same = []( const std::vector<std::string> &x, const std::vector<std::string> &y ) {
		if ( x.size() != y.size() ) { return false; }
		for ( size_t i = 0; i < x.size(); ++i ) {
			if ( !EqualFolded( x[i].c_str(), y[i].c_str() ) ) { return false; }
		}
		return true;
	};
	return a.stages == b.stages && same( a.names, b.names ) && same( a.types, b.types ) && same( a.surfaces, b.surfaces );
}

struct Resolution {
	bool	matched = false;
	bool	off = false;
	Values	values;
	int		layer = -1;		// of the first rule that matched
	int		rule = -1;
};

// Layers are tried in order, and the rules of a layer from the first to the
// last. The first match decides whether the material takes part; a later match
// only fills values the earlier ones left open, so an override may name just
// the one it changes. "off" therefore works only as the first match.
static inline Resolution Resolve( const Table *const *layers, int numLayers, const Query &query ) {
	Resolution result;
	unsigned int open = VALUE_ALL;
	for ( int layer = 0; layer < numLayers && open != 0; ++layer ) {
		if ( layers[layer] == NULL ) { continue; }
		const std::vector<Rule> &rules = layers[layer]->rules;
		for ( size_t i = 0; i < rules.size() && open != 0; ++i ) {
			const Rule &rule = rules[i];
			if ( ( rule.off && result.matched ) || !RuleMatches( rule, query ) ) { continue; }
			if ( !result.matched ) {
				result.matched = true;
				result.layer = layer;
				result.rule = (int)i;
				if ( rule.off ) {
					result.off = true;
					return result;
				}
			}
			const unsigned int take = rule.valueMask & open;
			if ( take & VALUE_ROUGHNESS ) { result.values.roughness = rule.values.roughness; }
			if ( take & VALUE_METALNESS ) { result.values.metalness = rule.values.metalness; }
			if ( take & VALUE_REFLECTION ) { result.values.reflection = rule.values.reflection; }
			open &= ~take;
		}
	}
	return result;
}

/*
===============================================================================

Rule text

	version 1
	replaceDefaults
	rule {
		name		"*metal*" "*steel*"
		type		solidmetal
		surface		metal
		stage		specular
		roughness	0.5
		metalness	0.8
		reflect		0.6
	}
	rule { name "textures/banners*" off }

A selector may be left out, and the values too when a later rule gives them.
Comments are C and C++ comments. replaceDefaults drops the built-in table.

===============================================================================
*/

class TableLexer {
public:
	enum TokenKind { TOKEN_END, TOKEN_WORD, TOKEN_STRING, TOKEN_OPEN, TOKEN_CLOSE, TOKEN_BAD };

	TableLexer( const char *text, size_t length ) : cursor( text ), end( text + length ) {}

	// The token's text is at most MAX_PATTERN_LENGTH characters.
	TokenKind Next( std::string &token ) {
		token.clear();
		if ( !SkipBlank() ) { return TOKEN_BAD; }
		tokenLine = line;
		if ( cursor >= end ) { return TOKEN_END; }
		const char c = *cursor;
		if ( c == '{' ) { ++cursor; return TOKEN_OPEN; }
		if ( c == '}' ) { ++cursor; return TOKEN_CLOSE; }
		if ( c == '"' ) {
			++cursor;
			while ( cursor < end && *cursor != '"' ) {
				if ( !Printable( *cursor ) || token.size() >= (size_t)MAX_PATTERN_LENGTH ) { return TOKEN_BAD; }
				token.push_back( *cursor++ );
			}
			if ( cursor >= end ) { return TOKEN_BAD; }
			++cursor;
			return TOKEN_STRING;
		}
		while ( cursor < end && !Blank( *cursor ) && *cursor != '{' && *cursor != '}' && *cursor != '"' ) {
			if ( !Printable( *cursor ) || token.size() >= (size_t)MAX_PATTERN_LENGTH ) { return TOKEN_BAD; }
			token.push_back( *cursor++ );
		}
		return TOKEN_WORD;
	}

	int Line() const { return tokenLine; }

private:
	static bool Blank( char c ) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }
	static bool Printable( char c ) { return c >= 32 && c < 127; }

	bool SkipBlank() {
		while ( cursor < end ) {
			if ( Blank( *cursor ) ) {
				if ( *cursor == '\n' ) { ++line; }
				++cursor;
			} else if ( *cursor == '/' && end - cursor >= 2 && cursor[1] == '/' ) {
				while ( cursor < end && *cursor != '\n' ) { ++cursor; }
			} else if ( *cursor == '/' && end - cursor >= 2 && cursor[1] == '*' ) {
				cursor += 2;
				while ( end - cursor >= 2 && !( cursor[0] == '*' && cursor[1] == '/' ) ) {
					if ( *cursor == '\n' ) { ++line; }
					++cursor;
				}
				if ( end - cursor < 2 ) {
					tokenLine = line;
					cursor = end;
					return false;	// never closed
				}
				cursor += 2;
			} else {
				return true;
			}
		}
		return true;
	}

	const char *	cursor;
	const char *	end;
	int				line = 1;
	int				tokenLine = 1;
};

static inline bool Fail( ParseError &error, int line, const char *format, const char *detail = "" ) {
	error.line = line;
	snprintf( error.message, sizeof( error.message ), format, detail );
	return false;
}

// A plain decimal between zero and one. Signs, exponents, hexadecimal and the
// words that a C parser reads as numbers are all refused, whatever the locale.
static inline bool ParseUnitValue( const std::string &token, float &value ) {
	if ( token.empty() || token.size() > 12 ) { return false; }
	double whole = 0.0, scale = 1.0;
	int digits = 0;
	bool point = false;
	for ( char c : token ) {
		if ( c == '.' && !point ) {
			point = true;
		} else if ( c >= '0' && c <= '9' ) {
			whole = whole * 10.0 + ( c - '0' );
			scale = point ? scale * 10.0 : scale;
			++digits;
		} else {
			return false;
		}
	}
	const double result = whole / scale;
	if ( digits == 0 || result > 1.0 ) { return false; }
	value = (float)result;
	return true;
}

// One rule's selectors and values. With `braced` it ends at the closing brace,
// otherwise at the end of the text (a console command).
static inline bool ParseRuleBody( TableLexer &lexer, bool braced, Rule &rule, ParseError &error ) {
	std::string token;
	TableLexer::TokenKind kind = lexer.Next( token );
	for ( ;; ) {
		if ( kind == TableLexer::TOKEN_BAD ) {
			return Fail( error, lexer.Line(), "malformed or overlong token" );
		}
		if ( kind == ( braced ? TableLexer::TOKEN_CLOSE : TableLexer::TOKEN_END ) ) { break; }
		if ( kind != TableLexer::TOKEN_WORD ) {
			return Fail( error, lexer.Line(), kind == TableLexer::TOKEN_END ? "rule is not closed" : "expected a keyword" );
		}
		const std::string keyword = token;
		std::vector<std::string> *patterns = EqualFolded( keyword.c_str(), "name" ) ? &rule.names
			: EqualFolded( keyword.c_str(), "type" ) ? &rule.types
			: EqualFolded( keyword.c_str(), "surface" ) ? &rule.surfaces : NULL;
		if ( patterns != NULL ) {
			// one pattern, then any further quoted ones
			kind = lexer.Next( token );
			if ( ( kind != TableLexer::TOKEN_WORD && kind != TableLexer::TOKEN_STRING ) || token.empty() ) {
				return Fail( error, lexer.Line(), "'%s' needs a pattern", keyword.c_str() );
			}
			do {
				if ( token.empty() ) { return Fail( error, lexer.Line(), "'%s' has an empty pattern", keyword.c_str() ); }
				if ( patterns->size() >= (size_t)MAX_PATTERNS ) {
					return Fail( error, lexer.Line(), "too many '%s' patterns in one rule", keyword.c_str() );
				}
				patterns->push_back( token );
				kind = lexer.Next( token );
			} while ( kind == TableLexer::TOKEN_STRING );
			continue;
		}
		if ( EqualFolded( keyword.c_str(), "stage" ) ) {
			kind = lexer.Next( token );
			unsigned int bit = 0;
			for ( int i = 0; i < NUM_STAGE_PROPERTIES; ++i ) {
				if ( kind == TableLexer::TOKEN_WORD && EqualFolded( token.c_str(), STAGE_PROPERTY_NAMES[i].name ) ) {
					bit = STAGE_PROPERTY_NAMES[i].bit;
				}
			}
			if ( bit == 0 ) { return Fail( error, lexer.Line(), "unknown stage property '%s'", token.c_str() ); }
			rule.stages |= bit;
			kind = lexer.Next( token );
			continue;
		}
		if ( EqualFolded( keyword.c_str(), "off" ) ) {
			rule.off = true;
			kind = lexer.Next( token );
			continue;
		}
		float *target = NULL;
		unsigned int bit = 0;
		if ( EqualFolded( keyword.c_str(), "roughness" ) ) {
			target = &rule.values.roughness;
			bit = VALUE_ROUGHNESS;
		} else if ( EqualFolded( keyword.c_str(), "metalness" ) ) {
			target = &rule.values.metalness;
			bit = VALUE_METALNESS;
		} else if ( EqualFolded( keyword.c_str(), "reflect" ) ) {
			target = &rule.values.reflection;
			bit = VALUE_REFLECTION;
		} else {
			return Fail( error, lexer.Line(), "unknown keyword '%s'", keyword.c_str() );
		}
		kind = lexer.Next( token );
		if ( kind != TableLexer::TOKEN_WORD || !ParseUnitValue( token, *target ) ) {
			return Fail( error, lexer.Line(), "'%s' needs a number from 0 to 1", keyword.c_str() );
		}
		if ( rule.valueMask & bit ) { return Fail( error, lexer.Line(), "'%s' is given twice", keyword.c_str() ); }
		rule.valueMask |= bit;
		kind = lexer.Next( token );
	}
	if ( rule.names.empty() && rule.types.empty() && rule.surfaces.empty() && rule.stages == 0 ) {
		return Fail( error, lexer.Line(), "rule selects nothing (name, type, surface or stage)" );
	}
	if ( rule.off == ( rule.valueMask != 0 ) ) {
		return Fail( error, lexer.Line(), rule.off ? "a rule is either off or has values" : "rule has no values" );
	}
	return true;
}

static inline bool ParseRule( const char *text, size_t length, Rule &rule, ParseError &error ) {
	rule = Rule();
	error = ParseError();
	if ( text == NULL || length > MAX_TABLE_BYTES ) { return Fail( error, 0, "rule is too long" ); }
	TableLexer lexer( text, length );
	return ParseRuleBody( lexer, false, rule, error );
}

// The table is only replaced when the whole text is valid.
static inline bool ParseTable( const char *text, size_t length, Table &table, ParseError &error ) {
	error = ParseError();
	if ( text == NULL ) { return Fail( error, 0, "no text" ); }
	if ( length > MAX_TABLE_BYTES ) { return Fail( error, 0, "file is larger than 64 KiB" ); }
	Table parsed;
	TableLexer lexer( text, length );
	std::string token;
	TableLexer::TokenKind kind = lexer.Next( token );
	if ( kind != TableLexer::TOKEN_WORD || !EqualFolded( token.c_str(), "version" ) ) {
		return Fail( error, lexer.Line(), "the first keyword must be 'version'" );
	}
	kind = lexer.Next( token );
	if ( kind != TableLexer::TOKEN_WORD || token != std::to_string( TABLE_VERSION ) ) {
		return Fail( error, lexer.Line(), "unsupported version '%s'", token.c_str() );
	}
	for ( ;; ) {
		kind = lexer.Next( token );
		if ( kind == TableLexer::TOKEN_END ) { break; }
		if ( kind == TableLexer::TOKEN_WORD && EqualFolded( token.c_str(), "replaceDefaults" ) ) {
			parsed.replaceDefaults = true;
			continue;
		}
		if ( kind != TableLexer::TOKEN_WORD || !EqualFolded( token.c_str(), "rule" ) ) {
			return kind == TableLexer::TOKEN_BAD ? Fail( error, lexer.Line(), "malformed or overlong token" )
				: Fail( error, lexer.Line(), "expected 'rule', found '%s'", token.c_str() );
		}
		if ( parsed.rules.size() >= (size_t)MAX_RULES ) { return Fail( error, lexer.Line(), "more than 512 rules" ); }
		Rule rule;
		rule.line = lexer.Line();
		if ( lexer.Next( token ) != TableLexer::TOKEN_OPEN ) { return Fail( error, lexer.Line(), "expected '{' after 'rule'" ); }
		if ( !ParseRuleBody( lexer, true, rule, error ) ) { return false; }
		parsed.rules.push_back( std::move( rule ) );
	}
	table = std::move( parsed );
	return true;
}

// The console splits an unquoted "textures/x*" into "textures/x" and "*", and
// a lone star among a selector's patterns would match every material.
static inline bool WordsLookSplit( const std::vector<std::string> &words ) {
	bool wildcard = false;
	for ( const std::string &word : words ) {
		wildcard = wildcard || ( !word.empty() && word.find_first_not_of( "*?" ) == std::string::npos );
	}
	if ( !wildcard ) { return false; }
	int patterns = 0;
	for ( const std::string &word : words ) {
		bool keyword = false;
		for ( const char *name : { "name", "type", "surface", "stage", "roughness", "metalness", "reflect", "off" } ) {
			keyword = keyword || EqualFolded( word.c_str(), name );
		}
		if ( keyword ) {
			patterns = EqualFolded( word.c_str(), "name" ) || EqualFolded( word.c_str(), "type" )
				|| EqualFolded( word.c_str(), "surface" ) ? 0 : -1000;
		} else if ( ++patterns >= 2 ) {
			return true;
		}
	}
	return false;
}

// The rule text of a console command's words, which arrive without their
// quotes: whatever follows name, type or surface and is not itself a keyword
// is a pattern, and leading words before any keyword are name patterns.
static inline std::string RuleTextFromWords( const std::vector<std::string> &words ) {
	static const char *const keywords[] = { "name", "type", "surface", "stage", "roughness", "metalness", "reflect", "off" };
	std::string out;
	bool pattern = false;
	for ( size_t i = 0; i < words.size(); ++i ) {
		int keyword = -1;
		for ( int k = 0; k < (int)( sizeof( keywords ) / sizeof( keywords[0] ) ); ++k ) {
			if ( EqualFolded( words[i].c_str(), keywords[k] ) ) { keyword = k; }
		}
		if ( keyword >= 0 ) {
			pattern = keyword < 3;
			out += keywords[keyword];
		} else {
			if ( i == 0 ) {
				out += "name ";
				pattern = true;
			}
			out += pattern ? "\"" + words[i] + "\"" : words[i];
		}
		out += " ";
	}
	return out;
}

static inline std::string FormatRule( const Rule &rule ) {
	std::string out;
	const auto patterns = [&out]( const char *keyword, const std::vector<std::string> &list ) {
		for ( size_t i = 0; i < list.size(); ++i ) {
			out += i == 0 ? keyword : "";
			out += " \"";
			out += list[i];
			out += "\"";
		}
		if ( !list.empty() ) { out += " "; }
	};
	patterns( "name", rule.names );
	patterns( "type", rule.types );
	patterns( "surface", rule.surfaces );
	for ( int i = 0; i < NUM_STAGE_PROPERTIES; ++i ) {
		if ( rule.stages & STAGE_PROPERTY_NAMES[i].bit ) {
			out += "stage ";
			out += STAGE_PROPERTY_NAMES[i].name;
			out += " ";
		}
	}
	char number[48];
	const auto value = [&]( const char *keyword, unsigned int bit, float amount ) {
		if ( rule.valueMask & bit ) {
			// whole thousandths, so no locale can put a comma here
			const int thousandths = (int)( amount * 1000.0f + 0.5f );
			snprintf( number, sizeof( number ), "%s %d.%03d ", keyword, thousandths / 1000, thousandths % 1000 );
			out += number;
		}
	};
	value( "roughness", VALUE_ROUGHNESS, rule.values.roughness );
	value( "metalness", VALUE_METALNESS, rule.values.metalness );
	value( "reflect", VALUE_REFLECTION, rule.values.reflection );
	if ( rule.off ) { out += "off "; }
	if ( !out.empty() ) { out.pop_back(); }
	return out;
}

/*
===============================================================================

Sidecar maps

===============================================================================
*/

enum SidecarBit {
	SIDECAR_ORM		= 1 << 0,	// red AO, green roughness, blue metalness
	SIDECAR_RMAO	= 1 << 1,	// red roughness, green metalness, blue AO
	SIDECAR_AO		= 1 << 2	// red AO; also turns on micro-shadowing
};
static const int NUM_SIDECARS = 3;

static inline const char *SidecarSuffix( int index ) {
	static const char *const suffixes[NUM_SIDECARS] = { "_orm", "_rmao", "_ao" };
	return index >= 0 && index < NUM_SIDECARS ? suffixes[index] : "";
}

// The common start of a diffuse map's sidecar names: "x/wall" for "x/wall_d"
// and "x/wall". False for anything that is not a plain image file: an image
// program, an engine image, a name the image parser could not read back.
static inline bool SidecarStem( const char *imageName, char *stem, size_t stemSize ) {
	if ( stem == NULL || stemSize == 0 ) { return false; }
	stem[0] = '\0';
	if ( imageName == NULL || imageName[0] == '\0' || imageName[0] == '_' || imageName[0] == '/' || imageName[0] == '\\' ) {
		return false;
	}
	size_t length = 0;
	size_t dot = 0;
	for ( const char *c = imageName; *c != '\0'; ++c ) {
		const char folded = FoldChar( *c );
		const bool plain = ( folded >= 'a' && folded <= 'z' ) || ( folded >= '0' && folded <= '9' )
			|| folded == '_' || folded == '/' || folded == '.';
		if ( !plain || length + 1 >= stemSize || length >= (size_t)MAX_STEM_LENGTH ) {
			stem[0] = '\0';
			return false;
		}
		if ( folded == '/' ) { dot = 0; }
		if ( folded == '.' ) {
			if ( dot != 0 || length == 0 || stem[length - 1] == '/' ) {	// "a.b.tga", "..", ".x"
				stem[0] = '\0';
				return false;
			}
			dot = length;
		}
		stem[length++] = folded;
	}
	if ( dot != 0 ) { length = dot; }
	if ( length > 2 && stem[length - 2] == '_' && stem[length - 1] == 'd' ) { length -= 2; }
	if ( length == 0 || stem[length - 1] == '/' ) { length = 0; }
	stem[length] = '\0';
	return length > 0;
}

// The image program that yields the ORM layout every native owner binds, or
// false without a sidecar or when the names together are too long for one
// image. _orm wins over _rmao, and _ao replaces the AO channel of either.
static inline bool SidecarProgram( const char *stem, unsigned int found, char *program, size_t programSize ) {
	if ( program == NULL || programSize == 0 ) { return false; }
	program[0] = '\0';
	if ( stem == NULL || stem[0] == '\0' ) { return false; }
	const bool ao = ( found & SIDECAR_AO ) != 0;
	int written = 0;
	if ( found & SIDECAR_ORM ) {
		written = ao ? snprintf( program, programSize, "packAO( %s_orm, %s_ao )", stem, stem )
			: snprintf( program, programSize, "%s_orm", stem );
	} else if ( found & SIDECAR_RMAO ) {
		written = ao ? snprintf( program, programSize, "packAO( packRMAO( %s_rmao ), %s_ao )", stem, stem )
			: snprintf( program, programSize, "packRMAO( %s_rmao )", stem );
	} else if ( ao ) {
		written = snprintf( program, programSize, "packORM( %s_ao, _white, _white )", stem );
	} else {
		return false;
	}
	if ( written <= 0 || (size_t)written >= programSize || written > MAX_IMAGE_PROGRAM_LENGTH ) {
		program[0] = '\0';
		return false;
	}
	return true;
}

/*
===============================================================================

The decision

===============================================================================
*/

struct Decision {
	bool	enabled = false;
	Decline	reason = DECLINE_NONE;
	Values	values;					// with a packed sidecar, factors on its channels
	bool	packedSidecar = false;	// _orm or _rmao supplies roughness and metalness
	bool	microShadow = false;
	int		layer = -1;
	int		rule = -1;
};

// eligible: the answer of Eligible for the material. classify:
// r_pbrInferFromLegacyMaterials. sidecars: the maps found beside the diffuse
// map, none unless r_pbrSidecarMaps. An "off" rule keeps a material classic
// whatever lies beside it.
static inline Decision Decide( Decline eligible, const Resolution &resolution, bool classify, unsigned int sidecars ) {
	Decision decision;
	decision.layer = resolution.layer;
	decision.rule = resolution.rule;
	decision.values = resolution.values;
	decision.reason = eligible;
	if ( decision.reason != DECLINE_NONE ) { return decision; }
	if ( resolution.off ) {
		decision.reason = DECLINE_RULE_OFF;
		return decision;
	}
	if ( sidecars == 0 && ( !classify || !resolution.matched ) ) {
		decision.reason = DECLINE_NO_RULE;
		return decision;
	}
	decision.enabled = true;
	if ( sidecars & ( SIDECAR_ORM | SIDECAR_RMAO ) ) {
		decision.packedSidecar = true;
		decision.values.roughness = 1.0f;
		decision.values.metalness = 1.0f;
	}
	decision.microShadow = ( sidecars & SIDECAR_AO ) != 0;
	return decision;
}

// Everything a decision puts into a parsed material, so a changed rule or
// sidecar is found by comparing two numbers. Zero for a classic material.
static inline unsigned long long Signature( const Decision &decision, unsigned int sidecars ) {
	if ( !decision.enabled ) { return 0; }
	const auto quantized = []( float value ) { return (unsigned long long)( value * 65535.0f + 0.5f ); };
	return 1ull | ( (unsigned long long)( sidecars & 7u ) << 1 )
		| ( quantized( decision.values.roughness ) << 16 )
		| ( quantized( decision.values.metalness ) << 32 )
		| ( quantized( decision.values.reflection ) << 48 );
}

} // namespace autopbr
} // namespace openq4

#pragma pop_macro( "snprintf" )

#endif
