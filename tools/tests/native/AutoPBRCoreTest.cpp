#include "src/renderer/AutoPBRCore.h"
#include "src/renderer/AutoPBRDefaults.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace openq4::autopbr;

static int g_failures = 0;

#define CHECK( cond, msg ) do { \
	if ( !( cond ) ) { \
		std::fprintf( stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg ); \
		g_failures++; \
	} \
} while ( 0 )

static Traits LitTraits() {
	Traits traits;
	traits.bumpStages = traits.diffuseStages = traits.specularStages = 1;
	return traits;
}

static Resolution Classify( const Table &table, const char *name, const char *type = "", const char *surface = "",
		unsigned int stages = STAGE_OPAQUE | STAGE_SPECULAR ) {
	const Table *layers[1] = { &table };
	Query query;
	query.name = name;
	query.type = type;
	query.surface = surface;
	query.stages = stages;
	return Resolve( layers, 1, query );
}

static bool Parses( const std::string &text, Table &table, ParseError &error ) {
	return ParseTable( text.c_str(), text.size(), table, error );
}

static bool TableIsBounded( const Table &table ) {
	if ( table.rules.size() > (size_t)MAX_RULES ) { return false; }
	for ( const Rule &rule : table.rules ) {
		for ( const std::vector<std::string> *list : { &rule.names, &rule.types, &rule.surfaces } ) {
			if ( list->size() > (size_t)MAX_PATTERNS ) { return false; }
			for ( const std::string &pattern : *list ) {
				if ( pattern.empty() || pattern.size() > (size_t)MAX_PATTERN_LENGTH ) { return false; }
			}
		}
		if ( rule.names.empty() && rule.types.empty() && rule.surfaces.empty() && rule.stages == 0 ) { return false; }
		if ( rule.off == ( rule.valueMask != 0 ) ) { return false; }
		for ( const float value : { rule.values.roughness, rule.values.metalness, rule.values.reflection } ) {
			if ( !std::isfinite( value ) || value < 0.0f || value > 1.0f ) { return false; }
		}
	}
	return true;
}

static void TestGlob() {
	CHECK( GlobMatch( "*", "" ), "a star matches nothing" );
	CHECK( GlobMatch( "*metal*", "textures/common_walls/Metal_01" ), "case does not matter" );
	CHECK( GlobMatch( "textures/*wall*", "textures\\hub\\sh_wallsection_07" ), "slash direction does not matter" );
	CHECK( GlobMatch( "a?c", "abc" ) && !GlobMatch( "a?c", "ac" ), "a question mark is one character" );
	CHECK( !GlobMatch( "abc", "abcd" ) && !GlobMatch( "abcd", "abc" ), "a plain pattern matches whole names" );
	CHECK( GlobMatch( "*a*b*c", "xxaxxbxxc" ) && !GlobMatch( "*a*b*c", "xxaxxbxxcd" ), "several stars" );
	CHECK( !GlobMatch( NULL, "a" ) && !GlobMatch( "a", NULL ), "null text is no match" );
	// The worst backtracking case stays cheap: only the last star is retried.
	const std::string text( 4096, 'a' );
	CHECK( !GlobMatch( "*a*a*a*a*a*a*a*a*a*a*a*a*b", text.c_str() ), "pathological pattern terminates" );
}

static void TestParser() {
	Table table;
	ParseError error;
	CHECK( Parses( "version 1\n// nothing\n/* at all */", table, error ) && table.rules.empty() && !table.replaceDefaults,
		"an empty table is valid" );
	CHECK( Parses( "VERSION 1 replaceDefaults rule{name a \"b*\" type t surface s stage glow stage perforated roughness 0.25 metalness 1 reflect .5}",
			table, error )
		&& table.replaceDefaults && table.rules.size() == 1 && table.rules[0].names.size() == 2
		&& table.rules[0].names[1] == "b*" && table.rules[0].types.size() == 1 && table.rules[0].surfaces.size() == 1
		&& table.rules[0].stages == ( STAGE_GLOW | STAGE_PERFORATED ) && table.rules[0].valueMask == VALUE_ALL
		&& table.rules[0].values.roughness == 0.25f && table.rules[0].values.metalness == 1.0f
		&& table.rules[0].values.reflection == 0.5f, "every keyword is read" );
	CHECK( Parses( "version 1\r\nrule\r\n{\r\nname \"x\" off\r\n}\r\n", table, error ) && table.rules.size() == 1
		&& table.rules[0].off && table.rules[0].line == 2, "CRLF text keeps its line numbers" );

	static const struct { const char *text; int line; const char *what; } bad[] = {
		{ "", 1, "empty file" },
		{ "rule { name a off }", 1, "missing version" },
		{ "version 2", 1, "unknown version" },
		{ "version", 1, "version without a number" },
		{ "version 1\nfoo", 2, "unknown top-level word" },
		{ "version 1\nrule name a off", 2, "missing brace" },
		{ "version 1\nrule { name a off", 2, "unclosed rule" },
		{ "version 1\nrule { }", 2, "empty rule" },
		{ "version 1\nrule { roughness 0.5 }", 2, "rule without a selector" },
		{ "version 1\nrule { name a }", 2, "rule without a value" },
		{ "version 1\nrule { name a off roughness 0.5 }", 2, "off with a value" },
		{ "version 1\nrule { name }", 2, "name without a pattern" },
		{ "version 1\nrule { name \"\" off }", 2, "empty pattern" },
		{ "version 1\nrule { name a \"\" off }", 2, "empty second pattern" },
		{ "version 1\nrule { name \"a off }", 2, "unclosed string" },
		{ "version 1\nrule { name \"a\nb\" off }", 2, "string across lines" },
		{ "version 1\nrule { name a stage shiny }", 2, "unknown stage property" },
		{ "version 1\nrule { name a gloss 1 }", 2, "unknown keyword" },
		{ "version 1\nrule { name a roughness }", 2, "value missing" },
		{ "version 1\nrule { name a roughness -0.1 }", 2, "negative value" },
		{ "version 1\nrule { name a roughness +0.1 }", 2, "signed value" },
		{ "version 1\nrule { name a roughness 1.01 }", 2, "value above one" },
		{ "version 1\nrule { name a roughness 1e-1 }", 2, "exponent" },
		{ "version 1\nrule { name a roughness nan }", 2, "not a number" },
		{ "version 1\nrule { name a roughness inf }", 2, "infinity" },
		{ "version 1\nrule { name a roughness 0x1 }", 2, "hexadecimal" },
		{ "version 1\nrule { name a roughness 0.5.5 }", 2, "two points" },
		{ "version 1\nrule { name a roughness . }", 2, "a lone point" },
		{ "version 1\nrule { name a roughness 0,5 }", 2, "decimal comma" },
		{ "version 1\nrule { name a roughness \"0.5\" }", 2, "quoted value" },
		{ "version 1\nrule { name a roughness 0.0000000000001 }", 2, "overlong value" },
		{ "version 1\nrule { name a roughness 0.5 roughness 0.6 }", 2, "value twice" },
		{ "version 1\nrule { name a off }\n/* open", 3, "unclosed comment" },
		{ "version 1\nrule { name \"a\x01\" off }", 2, "control character" },
		{ "version 1\nrule { name \"\xc3\xa9\" off }", 2, "non-ASCII pattern" },
	};
	Table kept;
	CHECK( Parses( "version 1 rule { name keep off }", kept, error ), "seed table" );
	for ( const auto &entry : bad ) {
		const bool parsed = Parses( entry.text, kept, error );
		CHECK( !parsed, entry.what );
		CHECK( parsed || ( error.message[0] != '\0' && error.line == entry.line ), entry.what );
		CHECK( kept.rules.size() == 1 && kept.rules[0].names[0] == "keep", "a rejected file leaves the table alone" );
	}
	// an embedded NUL is not the end of the text
	const std::string nul( "version 1\nrule { name a off }\0junk", 34 );
	CHECK( !Parses( nul, table, error ), "embedded NUL" );
	CHECK( !ParseTable( NULL, 0, table, error ), "null text" );
}

static void TestBounds() {
	Table table;
	ParseError error;
	std::string rules = "version 1\n";
	for ( int i = 0; i < MAX_RULES; ++i ) { rules += "rule { name a off }\n"; }
	CHECK( Parses( rules, table, error ) && table.rules.size() == (size_t)MAX_RULES, "the most rules" );
	rules += "rule { name a off }\n";
	CHECK( !Parses( rules, table, error ), "one rule too many" );

	const auto patternRule = []( int count, int length ) {
		std::string text = "version 1 rule { name";
		for ( int i = 0; i < count; ++i ) { text += " \"" + std::string( (size_t)length, 'x' ) + "\""; }
		return text + " off }";
	};
	CHECK( Parses( patternRule( MAX_PATTERNS, MAX_PATTERN_LENGTH ), table, error ), "the most and longest patterns" );
	CHECK( !Parses( patternRule( MAX_PATTERNS + 1, 4 ), table, error ), "one pattern too many" );
	CHECK( !Parses( patternRule( 1, MAX_PATTERN_LENGTH + 1 ), table, error ), "pattern too long" );
	CHECK( !Parses( "version 1 rule { name " + std::string( 5000, 'y' ) + " off }", table, error ), "bare word too long" );

	std::string padded = "version 1 ";
	padded.resize( MAX_TABLE_BYTES, ' ' );
	CHECK( Parses( padded, table, error ), "the largest file" );
	padded += ' ';
	CHECK( !Parses( padded, table, error ), "one byte too large" );
}

static uint32_t g_seed = 0x1ee7c0deu;
static uint32_t Random() {
	g_seed ^= g_seed << 13;
	g_seed ^= g_seed >> 17;
	g_seed ^= g_seed << 5;
	return g_seed;
}

static void TestFuzz() {
	const std::string defaults( OPENQ4_AUTO_PBR_DEFAULT_TABLE );
	static const char *const words[] = { "version", "1", "rule", "{", "}", "name", "type", "surface", "stage", "glow", "opaque",
		"roughness", "metalness", "reflect", "off", "replaceDefaults", "0.5", "1.0", "2", "-1", "\"*a*\"", "\"", "//", "/*", "*/",
		"\n", "\t", "textures/x", "\"\"", "\\", "\x7f", "\xff" };
	const int numWords = (int)( sizeof( words ) / sizeof( words[0] ) );
	int accepted = 0;
	Table table;
	ParseError error;
	for ( int round = 0; round < 40000; ++round ) {
		std::string text;
		if ( round & 1 ) {
			// token soup, usually with a valid start so it reaches the rules
			if ( Random() % 8 ) { text = "version 1 "; }
			const int count = (int)( Random() % 40 );
			for ( int i = 0; i < count; ++i ) {
				text += words[Random() % (uint32_t)numWords];
				if ( Random() % 6 ) { text += ' '; }
			}
		} else {
			// the real table with damage: flipped, dropped, copied and cut bytes
			const size_t start = Random() % 64 ? 0 : Random() % defaults.size();
			text = defaults.substr( start, 1 + Random() % ( defaults.size() - start ) );
			const int damage = (int)( Random() % 5 );
			for ( int i = 0; i < damage && !text.empty(); ++i ) {
				const size_t at = Random() % text.size();
				switch ( Random() % 4 ) {
					case 0: text[at] = (char)( Random() & 255 ); break;
					case 1: text.erase( at, 1 + Random() % 9 ); break;
					case 2: text.insert( at, words[Random() % (uint32_t)numWords] ); break;
					default: text.insert( at, text.substr( at / 2, Random() % 60 ) ); break;
				}
			}
		}
		// An exact-size heap copy lets a sanitizer see any read past the end.
		std::vector<char> exact( text.begin(), text.end() );
		if ( exact.empty() ) { exact.reserve( 1 ); }
		if ( ParseTable( exact.data() != NULL ? exact.data() : "", exact.size(), table, error ) ) {
			++accepted;
			if ( !TableIsBounded( table ) ) {
				CHECK( false, "an accepted table breaks its limits" );
				break;
			}
			const Resolution resolution = Classify( table, "textures/common_walls/wall1_2v", "solidmetal", "metal" );
			CHECK( resolution.values.roughness >= 0.0f && resolution.values.roughness <= 1.0f, "resolved value in range" );
		} else if ( error.message[0] == '\0' || std::memchr( error.message, '\0', sizeof( error.message ) ) == NULL ) {
			CHECK( false, "a rejected table has a bounded message" );
			break;
		}

		// the same bytes as a material image name
		char stem[MAX_STEM_LENGTH + 8];
		if ( SidecarStem( text.c_str(), stem, sizeof( stem ) ) ) {
			CHECK( std::strlen( stem ) <= (size_t)MAX_STEM_LENGTH && std::strpbrk( stem, "( ),\"{}" ) == NULL
				&& std::strstr( stem, ".." ) == NULL, "a stem is a plain path" );
		}
	}
	CHECK( accepted > 200, "the fuzz reaches accepted tables too" );
	std::printf( "fuzz: %d of 40000 texts accepted\n", accepted );
}

static void TestResolution() {
	Table live, file, builtin;
	ParseError error;
	CHECK( Parses( "version 1 rule { name \"*/wall_a\" metalness 0.9 }", live, error ), "live table" );
	CHECK( Parses( "version 1 rule { name \"*/wall_*\" roughness 0.3 metalness 0.1 } rule { name \"*/door\" off }", file, error ), "file table" );
	CHECK( Parses( "version 1 rule { name \"*/skip\" off } rule { type metal roughness 0.4 metalness 0.8 reflect 0.7 } "
			"rule { name \"*\" roughness 0.6 metalness 0.0 reflect 0.2 }", builtin, error ), "built-in table" );
	const Table *layers[3] = { &live, &file, &builtin };
	Query query;
	query.name = "textures/wall_a";
	query.type = "metal";
	Resolution result = Resolve( layers, 3, query );
	CHECK( result.matched && !result.off && result.layer == 0 && result.rule == 0, "the live rule decides" );
	CHECK( result.values.metalness == 0.9f && result.values.roughness == 0.3f && result.values.reflection == 0.7f,
		"open values fall through to the next match" );
	query.name = "textures/door";
	result = Resolve( layers, 3, query );
	CHECK( result.matched && result.off && result.layer == 1 && result.rule == 1, "off as the first match" );
	Table revive;
	CHECK( Parses( "version 1 rule { name \"*/door\" roughness 0.5 }", revive, error ), "reviving table" );
	layers[0] = &revive;
	result = Resolve( layers, 3, query );
	CHECK( result.matched && !result.off && result.values.roughness == 0.5f && result.values.metalness == 0.8f,
		"a value set above an off rule revives the material" );
	layers[0] = layers[1] = NULL;
	query.name = "x";
	query.type = "";
	result = Resolve( layers, 3, query );
	CHECK( result.matched && result.layer == 2 && result.rule == 2 && result.values.reflection == 0.2f, "missing layers are skipped" );
	result = Resolve( layers, 2, query );
	CHECK( !result.matched, "no layer, no match" );

	Rule rule, again;
	CHECK( ParseRule( "name a roughness 0.5", 20, rule, error ) && rule.names[0] == "a", "a console rule" );
	CHECK( !ParseRule( "name a roughness 0.5 }", 22, rule, error ), "a console rule has no brace" );
	std::string text = RuleTextFromWords( { "textures/a*", "roughness", "0.5", "metalness", "1" } );
	CHECK( ParseRule( text.c_str(), text.size(), rule, error ) && rule.names.size() == 1 && rule.names[0] == "textures/a*"
		&& rule.values.metalness == 1.0f, "leading words are name patterns" );
	text = RuleTextFromWords( { "type", "rock", "sand", "stage", "glow", "off" } );
	CHECK( ParseRule( text.c_str(), text.size(), rule, error ) && rule.types.size() == 2 && rule.off && rule.stages == STAGE_GLOW,
		"console words regain their quotes" );
	text = FormatRule( rule );
	CHECK( ParseRule( text.c_str(), text.size(), again, error ) && SameSelector( rule, again ) && again.off, "a printed rule reads back" );
	text = RuleTextFromWords( { "a", "roughness", "0.123", "reflect", "0.045" } );
	CHECK( ParseRule( text.c_str(), text.size(), rule, error ), "values rule" );
	CHECK( FormatRule( rule ) == "name \"a\" roughness 0.123 reflect 0.045", "values print in thousandths" );
	CHECK( !SameSelector( rule, again ), "different selectors" );
	CHECK( WordsLookSplit( { "textures/x", "*", "roughness", "0.5" } ) && WordsLookSplit( { "type", "*", "metal", "*", "off" } ),
		"an unquoted wildcard is noticed" );
	CHECK( !WordsLookSplit( { "*", "roughness", "0.5" } ) && !WordsLookSplit( { "*metal*", "*steel*", "off" } )
		&& !WordsLookSplit( { "name", "*", "type", "rock", "stage", "glow", "off" } ), "whole patterns are not" );
	text = RuleTextFromWords( {} );
	CHECK( !ParseRule( text.c_str(), text.size(), rule, error ), "no words, no rule" );
}

static void TestDefaults() {
	Table table;
	ParseError error;
	const bool parsed = ParseTable( OPENQ4_AUTO_PBR_DEFAULT_TABLE, sizeof( OPENQ4_AUTO_PBR_DEFAULT_TABLE ) - 1, table, error );
	if ( !parsed ) { std::fprintf( stderr, "default table line %d: %s\n", error.line, error.message ); }
	CHECK( parsed, "the built-in table parses" );
	CHECK( TableIsBounded( table ) && !table.replaceDefaults, "the built-in table keeps its limits" );

	static const struct { const char *name, *type, *surface; float minMetal, maxMetal, minRough, maxRough; } stock[] = {
		{ "textures/rock/sharprock01_brown", "rock", "", 0.0f, 0.05f, 0.85f, 1.0f },
		{ "textures/rock/skysand1", "sand", "", 0.0f, 0.05f, 0.85f, 1.0f },
		{ "textures/common_misc/concrete02", "concrete", "", 0.0f, 0.05f, 0.7f, 1.0f },
		{ "textures/terminal/t1_metal1dark", "", "", 0.6f, 0.9f, 0.3f, 0.6f },
		{ "textures/common_misc/c_railing01", "", "", 0.6f, 0.9f, 0.3f, 0.6f },
		{ "textures/tram/tr_wall_01_grime", "", "", 0.3f, 0.7f, 0.7f, 0.9f },
		{ "models/characters/marine_heads/kane3_mp", "flesh", "", 0.0f, 0.05f, 0.35f, 0.7f },
		{ "models/characters/marine/eye_voss", "flesh", "", 0.0f, 0.05f, 0.1f, 0.4f },
		{ "models/weapons/rocketlauncher/view_r_test", "", "", 0.5f, 0.9f, 0.3f, 0.6f },
		{ "models/items/ammo/rocketlauncher", "", "", 0.3f, 0.9f, 0.3f, 0.6f },
		{ "textures/glass/patternglass4", "glass", "", 0.0f, 0.05f, 0.0f, 0.3f },
		{ "models/splashdamage/anything", "", "", 0.3f, 0.7f, 0.3f, 0.6f },
	};
	for ( const auto &entry : stock ) {
		const Resolution result = Classify( table, entry.name, entry.type, entry.surface );
		CHECK( result.matched && !result.off && result.values.metalness >= entry.minMetal && result.values.metalness <= entry.maxMetal
			&& result.values.roughness >= entry.minRough && result.values.roughness <= entry.maxRough, entry.name );
	}
	CHECK( Classify( table, "textures/skies/skybox1" ).off && Classify( table, "gfx/decals/strogg/arc1" ).off, "skies and gfx stay classic" );
	const Resolution matte = Classify( table, "textures/common_walls/ba_wall1_1", "", "", STAGE_OPAQUE | STAGE_NO_SPECULAR );
	CHECK( matte.matched && matte.values.roughness > 0.75f && matte.values.metalness < 0.2f, "no specular map is matte" );
	// Nothing in the table can turn into an unlit black metal or a mirror.
	for ( const Rule &rule : table.rules ) {
		if ( rule.valueMask & VALUE_METALNESS ) {
			CHECK( rule.values.metalness < 0.5f || rule.values.reflection >= 0.5f, "a metal reflects its surroundings" );
		}
		if ( rule.valueMask & VALUE_ROUGHNESS ) { CHECK( rule.values.roughness >= 0.1f, "no mirror finish" ); }
	}
}

static void TestEligibility() {
	CHECK( Eligible( LitTraits() ) == DECLINE_NONE, "a plain lit material" );
	Traits traits = LitTraits();
	traits.specularStages = 0;
	traits.glowStages = 2;
	traits.twoSided = true;
	CHECK( Eligible( traits ) == DECLINE_NONE, "glow stages, no specular map, two-sided" );
	traits = LitTraits();
	traits.perforated = traits.diffuseAlphaTest = true;
	CHECK( Eligible( traits ) == DECLINE_NONE, "an alpha-tested diffuse map" );

	const auto declines = []( Decline expected, void ( *change )( Traits & ) ) {
		Traits changed = LitTraits();
		change( changed );
		const bool ok = Eligible( changed ) == expected;
		if ( !ok ) { std::fprintf( stderr, "expected %s, got %s\n", DeclineName( expected ), DeclineName( Eligible( changed ) ) ); }
		CHECK( ok, "decline reason" );
		// neither the switch nor a sidecar map overrides a decline
		Resolution resolution;
		resolution.matched = true;
		CHECK( !Decide( Eligible( changed ), resolution, true, SIDECAR_ORM | SIDECAR_AO ).enabled, "a declined material stays classic" );
	};
	declines( DECLINE_AUTHORED_PBR, []( Traits &t ) { t.authoredPBR = true; } );
	declines( DECLINE_DEFAULTED, []( Traits &t ) { t.defaulted = true; } );
	declines( DECLINE_UNLIT, []( Traits &t ) { t.bumpStages = t.diffuseStages = t.specularStages = 0; } );
	declines( DECLINE_CUSTOM_PROGRAM, []( Traits &t ) { t.customProgram = true; } );
	declines( DECLINE_GUI, []( Traits &t ) { t.gui = true; } );
	declines( DECLINE_SKY, []( Traits &t ) { t.sky = true; } );
	declines( DECLINE_TRANSLUCENT, []( Traits &t ) { t.translucent = true; } );
	declines( DECLINE_SORT, []( Traits &t ) { t.specialSort = true; } );
	declines( DECLINE_POLYGON_OFFSET, []( Traits &t ) { t.polygonOffset = true; } );
	declines( DECLINE_DEFORM, []( Traits &t ) { t.deform = true; } );
	declines( DECLINE_SCENE_CAPTURE, []( Traits &t ) { t.needsSceneCapture = true; } );
	declines( DECLINE_DYNAMIC_IMAGE, []( Traits &t ) { t.dynamicImage = true; } );
	declines( DECLINE_FULLBRIGHT, []( Traits &t ) { t.fullbright = true; } );
	declines( DECLINE_STAGES, []( Traits &t ) { t.diffuseStages = 2; } );
	declines( DECLINE_STAGES, []( Traits &t ) { t.bumpStages = 2; } );
	declines( DECLINE_STAGES, []( Traits &t ) { t.specularStages = 2; } );
	declines( DECLINE_STAGES, []( Traits &t ) { t.diffuseStages = 0; } );
	declines( DECLINE_VERTEX_COLOR, []( Traits &t ) { t.vertexColor = true; } );
	declines( DECLINE_TEXGEN, []( Traits &t ) { t.generatedTexCoords = true; } );
	declines( DECLINE_TEXTURE_MATRIX, []( Traits &t ) { t.textureMatrix = true; } );
	declines( DECLINE_CONDITIONAL, []( Traits &t ) { t.conditional = true; } );
	declines( DECLINE_ALPHA_TEST, []( Traits &t ) { t.perforated = true; } );
	declines( DECLINE_ALPHA_TEST, []( Traits &t ) { t.otherAlphaTest = true; } );
	declines( DECLINE_MISSING_IMAGE, []( Traits &t ) { t.missingImage = true; } );
	for ( int i = 0; i < DECLINE_COUNT; ++i ) {
		CHECK( DeclineName( i ) != NULL && std::strcmp( DeclineName( i ), "unknown" ) != 0, "every reason has a name" );
	}
	CHECK( std::strcmp( DeclineName( DECLINE_COUNT ), "unknown" ) == 0 && std::strcmp( DeclineName( -1 ), "unknown" ) == 0, "bounded names" );
}

static void TestDecision() {
	const Traits traits = LitTraits();
	Resolution rule;
	rule.matched = true;
	rule.values.roughness = 0.4f;
	rule.values.metalness = 0.7f;
	rule.values.reflection = 0.6f;
	Resolution none;
	Resolution off;
	off.matched = off.off = true;

	Decision decision = Decide( Eligible( traits ), rule, false, 0 );
	CHECK( !decision.enabled && decision.reason == DECLINE_NO_RULE, "nothing requested, nothing classified" );
	decision = Decide( Eligible( traits ), rule, true, 0 );
	CHECK( decision.enabled && decision.values.metalness == 0.7f && !decision.packedSidecar && !decision.microShadow, "the rule's values" );
	decision = Decide( Eligible( traits ), none, true, 0 );
	CHECK( !decision.enabled && decision.reason == DECLINE_NO_RULE, "no rule" );
	decision = Decide( Eligible( traits ), rule, false, SIDECAR_ORM );
	CHECK( decision.enabled && decision.packedSidecar && decision.values.roughness == 1.0f && decision.values.metalness == 1.0f
		&& decision.values.reflection == 0.6f && !decision.microShadow, "a packed map brings its own roughness and metalness" );
	decision = Decide( Eligible( traits ), rule, false, SIDECAR_AO );
	CHECK( decision.enabled && !decision.packedSidecar && decision.values.roughness == 0.4f && decision.microShadow, "an AO map keeps the rule's values" );
	decision = Decide( Eligible( traits ), none, false, SIDECAR_AO | SIDECAR_RMAO );
	CHECK( decision.enabled && decision.packedSidecar && decision.microShadow, "sidecars need no rule" );
	decision = Decide( Eligible( traits ), off, true, SIDECAR_ORM | SIDECAR_AO );
	CHECK( !decision.enabled && decision.reason == DECLINE_RULE_OFF, "off wins over sidecars" );
	CHECK( Signature( decision, SIDECAR_ORM ) == 0, "a classic material has no signature" );

	const Decision base = Decide( Eligible( traits ), rule, true, 0 );
	Resolution changed = rule;
	changed.values.reflection = 0.61f;
	CHECK( Signature( base, 0 ) != 0 && Signature( base, 0 ) == Signature( Decide( Eligible( traits ), rule, true, 0 ), 0 ), "a stable signature" );
	CHECK( Signature( base, 0 ) != Signature( Decide( Eligible( traits ), changed, true, 0 ), 0 ), "a changed value changes it" );
	CHECK( Signature( Decide( Eligible( traits ), rule, true, SIDECAR_AO ), SIDECAR_AO ) != Signature( base, 0 ), "a sidecar changes it" );
}

static void TestSidecars() {
	static const struct { const char *image, *stem; } names[] = {
		{ "textures/common_walls/wall1_2v_d", "textures/common_walls/wall1_2v" },
		{ "Textures\\Hub\\Panel_D.tga", "textures/hub/panel" },
		{ "textures/hub/panel", "textures/hub/panel" },
		{ "a_d", "a" },
		{ "x/_d", "x/_d" },
	};
	char stem[MAX_STEM_LENGTH + 8];
	for ( const auto &entry : names ) {
		const bool ok = SidecarStem( entry.image, stem, sizeof( stem ) );
		if ( std::strcmp( entry.image, "x/_d" ) == 0 ) {
			CHECK( !ok, "an empty base name has no sidecars" );
			continue;
		}
		CHECK( ok && std::strcmp( stem, entry.stem ) == 0, entry.image );
	}
	for ( const char *image : { "", "_white", "_currentRender", "addnormals( a_local, b )", "makeAlpha(a)", "a b", "../../x_d", "a/../b_d",
			"/abs/path_d", "\\abs", "c:/x_d", "a-b_d", "a.b.tga", "dir/", ".tga", "caf\xc3\xa9_d" } ) {
		CHECK( !SidecarStem( image, stem, sizeof( stem ) ) && stem[0] == '\0', image );
	}
	CHECK( !SidecarStem( NULL, stem, sizeof( stem ) ) && !SidecarStem( "a", NULL, 0 ), "null names" );
	const std::string longest( (size_t)MAX_STEM_LENGTH, 'n' );
	CHECK( SidecarStem( longest.c_str(), stem, sizeof( stem ) ), "the longest name" );
	CHECK( !SidecarStem( ( longest + "n" ).c_str(), stem, sizeof( stem ) ), "one character too long" );
	char small[8];
	CHECK( !SidecarStem( "textures/hub/panel_d", small, sizeof( small ) ) && small[0] == '\0', "a small buffer is not overrun" );

	char program[1024];
	CHECK( SidecarProgram( "x/w", SIDECAR_ORM, program, sizeof( program ) ) && std::strcmp( program, "x/w_orm" ) == 0, "orm" );
	CHECK( SidecarProgram( "x/w", SIDECAR_RMAO, program, sizeof( program ) ) && std::strcmp( program, "packRMAO( x/w_rmao )" ) == 0, "rmao" );
	CHECK( SidecarProgram( "x/w", SIDECAR_AO, program, sizeof( program ) ) && std::strcmp( program, "packORM( x/w_ao, _white, _white )" ) == 0, "ao" );
	CHECK( SidecarProgram( "x/w", SIDECAR_ORM | SIDECAR_RMAO, program, sizeof( program ) ) && std::strcmp( program, "x/w_orm" ) == 0, "orm wins" );
	CHECK( SidecarProgram( "x/w", SIDECAR_ORM | SIDECAR_AO, program, sizeof( program ) )
		&& std::strcmp( program, "packAO( x/w_orm, x/w_ao )" ) == 0, "ao over orm" );
	CHECK( SidecarProgram( "x/w", SIDECAR_RMAO | SIDECAR_AO, program, sizeof( program ) )
		&& std::strcmp( program, "packAO( packRMAO( x/w_rmao ), x/w_ao )" ) == 0, "ao over rmao" );
	CHECK( !SidecarProgram( "x/w", 0, program, sizeof( program ) ) && program[0] == '\0', "no sidecar, no program" );
	CHECK( !SidecarProgram( "x/w", SIDECAR_AO, small, sizeof( small ) ) && small[0] == '\0', "a cut program is refused" );
	// The image manager ends the game over a name it cannot hold, so every
	// program of every stem either fits one or is refused.
	int refused = 0;
	for ( int length = 1; length <= MAX_STEM_LENGTH; ++length ) {
		const std::string deep( (size_t)length, 'n' );
		for ( unsigned int found = 1; found < 8; ++found ) {
			const bool ok = SidecarProgram( deep.c_str(), found, program, sizeof( program ) );
			CHECK( ok ? std::strlen( program ) <= (size_t)MAX_IMAGE_PROGRAM_LENGTH : program[0] == '\0', "a program fits an image name" );
			CHECK( ok || length > 100, "names of a usual length are never refused" );
			refused += ok ? 0 : 1;
		}
		CHECK( SidecarProgram( deep.c_str(), SIDECAR_ORM, program, sizeof( program ) ), "a single map always fits" );
	}
	CHECK( refused > 0, "the length limit is reached" );
	const std::string limit( ( MAX_IMAGE_PROGRAM_LENGTH - std::strlen( "packAO( _orm, _ao )" ) ) / 2, 'n' );
	CHECK( SidecarProgram( limit.c_str(), SIDECAR_ORM | SIDECAR_AO, program, sizeof( program ) )
		&& !SidecarProgram( ( limit + "n" ).c_str(), SIDECAR_ORM | SIDECAR_AO, program, sizeof( program ) ), "the longest pair" );
}

static void TestShading() {
	using namespace openq4PBRMath;
	for ( int i = 0; i <= 20; ++i ) {
		const float NoL = (float)i / 20.0f;
		CHECK( AutoPBRMicroShadow( 1.0f, NoL ) == 1.0f, "an open texel keeps all its light" );
		CHECK( AutoPBRMicroShadow( 0.0f, NoL ) == 0.0f || NoL == 1.0f, "a closed texel keeps none" );
		float previous = 0.0f;
		for ( int j = 0; j <= 20; ++j ) {
			const float shadow = AutoPBRMicroShadow( (float)j / 20.0f, NoL );
			CHECK( shadow >= previous && shadow <= 1.0f, "more opening, more light" );
			CHECK( shadow <= AutoPBRMicroShadow( (float)j / 20.0f, NoL + 0.05f ), "steeper light reaches deeper" );
			previous = shadow;
		}
	}
	CHECK( std::fabs( AutoPBRMicroShadow( 0.5f, 1.0f ) - 0.5f ) < 1.0e-6f, "a known value" );
	for ( const float roughness : { 0.05f, 0.2f, 0.5f, 0.8f, 1.0f } ) {
		for ( const float NoV : { 0.1f, 0.3f, 0.6f, 1.0f } ) {
			const float white = AutoPBRSurroundings( 1.0f, NoV, roughness, 1.0f, 1.0f ) * 3.14159265f;
			CHECK( std::fabs( white - 1.0f ) < 1.0e-4f, "a white conductor mirrors all of it" );
			CHECK( AutoPBRSurroundings( 1.0f, NoV, roughness, 1.0f, 0.0f ) == 0.0f, "no reflection value, no term" );
			float previous = 0.0f;
			for ( const float f0 : { 0.0f, 0.04f, 0.2f, 0.5f, 1.0f } ) {
				const float value = AutoPBRSurroundings( f0, NoV, roughness, 1.0f, 0.6f );
				CHECK( std::isfinite( value ) && value >= previous && value <= 0.6f / 3.14159f + 1.0e-4f, "bounded and rising with F0" );
				CHECK( AutoPBRSurroundings( f0, NoV, roughness, 0.4f, 0.6f ) <= value + 1.0e-6f, "occlusion only removes" );
				previous = value;
			}
		}
	}
	CHECK( std::strstr( OPENQ4_AUTO_PBR_GLSL, "AutoPBRMicroShadow" ) != NULL && std::strstr( OPENQ4_AUTO_PBR_GLSL, "AutoPBRSurroundings" ) != NULL,
		"the GLSL text holds both functions" );
}

int main() {
	TestGlob();
	TestParser();
	TestBounds();
	TestFuzz();
	TestResolution();
	TestDefaults();
	TestEligibility();
	TestDecision();
	TestSidecars();
	TestShading();
	if ( g_failures != 0 ) {
		std::fprintf( stderr, "AutoPBRCoreTest: %d failure(s)\n", g_failures );
		return 1;
	}
	std::printf( "AutoPBRCoreTest: all checks passed\n" );
	return 0;
}
