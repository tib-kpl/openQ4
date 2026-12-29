#include "tr_local.h"

#include <memory>
#include <string>
#include <vector>

#include "LightProfileCore.h"
#include "LightProfiles.h"
#ifndef OPENQ4_RENDERER_VK_MODULE
#include "ModernLightImageAtlas.h"
#endif

static const int LIGHT_PROFILE_SLOTS = 64;
static const int LIGHT_PROFILE_FILES = 256;
// Candela tables held for further shapes of the same file, in values. A file
// dropped to stay under this is read again when another shape needs it.
static const int LIGHT_PROFILE_TABLE_VALUES = 2 * 1024 * 1024;
// A slot last seen this many frames ago is in no frame still being drawn.
static const int LIGHT_PROFILE_REUSE_FRAMES = 4;
static const int LIGHT_PROFILE_SHAPE_VALUES = 9;
static const char LIGHT_PROFILE_IMAGE_PREFIX[] = "_lightProfile";

struct lightProfileFileEntry_t {
	idStr									name;
	uint64_t								contentHash;
	bool									usable;
	int										values;		// size of the candela table when it was read
	idStr									summary;
	std::unique_ptr<openq4::lightProfile_t>	profile;	// NULL while dropped
};

struct lightProfileKey_t {
	uint64_t	contentHash;
	float		intensity;
	float		referenceCandela;
	float		rotate;
	int32_t		byDirection;
	int32_t		shape[LIGHT_PROFILE_SHAPE_VALUES];
};

struct lightProfileSlot_t {
	bool					used;
	lightProfileKey_t		key;
	idStr					file;
	int						lastUsedFrame;
	idImage *				image;
	std::vector<byte>		levels;		// one byte per texel, kept for a reload of all images
};

static lightProfileSlot_t								slots[LIGHT_PROFILE_SLOTS];
static std::vector<std::unique_ptr<lightProfileFileEntry_t>>	files;
static int												bakedImages = 0;
static int												reusedSlots = 0;
static int												refusedLights = 0;
static bool												warnedFull = false;
static bool												warnedFiles = false;
static bool												warnedBackend = false;

/*
================
R_LightProfiles_DeclinedBy

The renderers that keep the authored images, by name. NULL when profiles draw.
================
*/
static const char *R_LightProfiles_DeclinedBy( void ) {
#ifdef OPENQ4_RENDERER_VK_MODULE
	return NULL;
#else
	if ( glConfig.backendCaps.profile == RENDERER_CONTEXT_PROFILE_ES ) {
		return "OpenGL ES";
	}
	if ( ( RendererDriverQuirks_LastReport().flags & RENDERER_DRIVER_QUIRK_DISABLE_ARB2_INTERACTIONS ) != 0 ) {
		return "Apple's OpenGL 2.1";
	}
	if ( !glConfig.GLSLProgramAvailable ) {
		return "an OpenGL context without GLSL";
	}
	return NULL;
#endif
}

/*
================
R_LightProfiles_GenerateImage

Also the callback that restores a slot's image when every image is reloaded, so
it finds its slot by the image's name.
================
*/
static void R_LightProfiles_GenerateImage( idImage *image ) {
	const int size = openq4::LIGHT_PROFILE_IMAGE_SIZE;
	const int texels = size * size;
	const int slotIndex = atoi( image->GetName() + sizeof( LIGHT_PROFILE_IMAGE_PREFIX ) - 1 );
	const lightProfileSlot_t &slot = slots[idMath::ClampInt( 0, LIGHT_PROFILE_SLOTS - 1, slotIndex )];

	idTempArray<byte> rgba( texels * 4 );
	const bool filled = slot.levels.size() == static_cast<size_t>( texels );
	for ( int i = 0; i < texels; i++ ) {
		const byte level = filled ? slot.levels[i] : 0;
		rgba[i * 4 + 0] = level;
		rgba[i * 4 + 1] = level;
		rgba[i * 4 + 2] = level;
		rgba[i * 4 + 3] = 255;
	}
	// Uncompressed and without mips: every path samples exactly these texels,
	// and the seam of an image addressed by direction has no derivative to blur.
	image->GenerateImage( rgba.Ptr(), size, size, TF_LINEAR,
		slot.key.byDirection != 0 ? TR_CLAMP : TR_CLAMP_TO_ZERO, TD_LOOKUP_TABLE_RGBA );
#ifndef OPENQ4_RENDERER_VK_MODULE
	// The atlas copied this image under the same pointer and perhaps the same name.
	R_ModernLightImageAtlas_Invalidate( image );
#endif
}

/*
================
R_LightProfiles_ReadFile

Goes through the file system like every asset, so a loose file is refused under
fs_restrict or a pure lock and a pak outside the server's list is not searched.
================
*/
static void R_LightProfiles_ReadFile( lightProfileFileEntry_t &entry ) {
	entry.usable = false;
	entry.values = 0;
	entry.contentHash = 0;
	entry.profile.reset();
	entry.summary = "not found";

	idFile *file = fileSystem->OpenFileRead( entry.name.c_str() );
	if ( file == NULL ) {
		common->Warning( "light profile '%s' was not found; its lights keep their own images", entry.name.c_str() );
		return;
	}
	const int length = file->Length();
	if ( length > openq4::LIGHT_PROFILE_MAX_FILE_BYTES ) {
		fileSystem->CloseFile( file );
		entry.summary = openq4::LightProfile_ErrorString( openq4::LIGHT_PROFILE_ERROR_TOO_LARGE );
		common->Warning( "light profile '%s': %s; its lights keep their own images", entry.name.c_str(), entry.summary.c_str() );
		return;
	}
	std::vector<char> text( Max( length, 0 ) );
	const int got = length > 0 ? file->Read( text.data(), length ) : 0;
	fileSystem->CloseFile( file );

	std::unique_ptr<openq4::lightProfile_t> profile( new openq4::lightProfile_t );
	const openq4::lightProfileError_t error = got == length
		? openq4::LightProfile_Parse( text.data(), text.size(), *profile ) : openq4::LIGHT_PROFILE_ERROR_TRUNCATED;
	if ( error != openq4::LIGHT_PROFILE_OK ) {
		entry.summary = openq4::LightProfile_ErrorString( error );
		common->Warning( "light profile '%s': %s; its lights keep their own images", entry.name.c_str(), entry.summary.c_str() );
		return;
	}
	entry.usable = true;
	entry.values = static_cast<int>( profile->candela.size() );
	entry.contentHash = openq4::LightProfile_HashBytes( text.data(), text.size() );
	entry.summary = va( "%s, symmetry %s, %d vertical x %d horizontal angles, peak %g cd",
		openq4::LightProfile_RevisionString( profile->revision ), openq4::LightProfile_SymmetryString( profile->symmetry ),
		static_cast<int>( profile->vertical.size() ), static_cast<int>( profile->horizontal.size() ), profile->maxCandela );
	entry.profile = std::move( profile );
}

static int R_LightProfiles_HeldValues( void ) {
	int values = 0;
	for ( size_t i = 0; i < files.size(); i++ ) {
		values += files[i]->profile != NULL ? files[i]->values : 0;
	}
	return values;
}

/*
================
R_LightProfiles_DropTables

Keeps the candela tables within their limit after a file was read. That file's
own stays, since its image is made next.
================
*/
static void R_LightProfiles_DropTables( const lightProfileFileEntry_t &keep ) {
	int values = R_LightProfiles_HeldValues();
	for ( size_t i = 0; i < files.size() && values > LIGHT_PROFILE_TABLE_VALUES; i++ ) {
		if ( files[i].get() != &keep && files[i]->profile != NULL ) {
			values -= files[i]->values;
			files[i]->profile.reset();
		}
	}
}

static lightProfileFileEntry_t *R_LightProfiles_FindFile( const idStr &name ) {
	for ( size_t i = 0; i < files.size(); i++ ) {
		if ( !files[i]->name.Icmp( name.c_str() ) ) {
			return files[i]->usable ? files[i].get() : NULL;
		}
	}
	if ( files.size() >= LIGHT_PROFILE_FILES ) {
		if ( !warnedFiles ) {
			warnedFiles = true;
			common->Warning( "more than %d light profile files; the rest keep their own images", LIGHT_PROFILE_FILES );
		}
		return NULL;
	}
	std::unique_ptr<lightProfileFileEntry_t> entry( new lightProfileFileEntry_t );
	entry->name = name;
	R_LightProfiles_ReadFile( *entry );
	files.push_back( std::move( entry ) );
	R_LightProfiles_DropTables( *files.back() );
	return files.back()->usable ? files.back().get() : NULL;
}

/*
================
R_LightProfiles_LoadTable

The candela table of a file that was read before. The contents may have changed
since; the caller takes the hash it finds then.
================
*/
static const openq4::lightProfile_t *R_LightProfiles_LoadTable( lightProfileFileEntry_t &entry ) {
	if ( entry.profile == NULL ) {
		R_LightProfiles_ReadFile( entry );
		R_LightProfiles_DropTables( entry );
	}
	return entry.profile.get();
}

/*
================
R_LightProfiles_Shape

What the image of this light depends on besides the profile and its options.
Neither the light's position nor its orientation is part of it.
================
*/
static bool R_LightProfiles_Shape( const renderLight_t &parms, int32_t shape[LIGHT_PROFILE_SHAPE_VALUES] ) {
	memset( shape, 0, LIGHT_PROFILE_SHAPE_VALUES * sizeof( shape[0] ) );
	if ( parms.pointLight ) {
		double radii[3];
		for ( int i = 0; i < 3; i++ ) {
			// as R_DeriveLightData has it
			const float radius = idMath::Fabs( parms.lightRadius[i] );
			radii[i] = radius > 1e-4f ? radius : 1.0f;
		}
		return openq4::LightProfile_QuantizeShape( radii, 3, shape );
	}
	idPlane lightProject[4];
	R_SetLightProject( lightProject, vec3_origin, parms.target, parms.right, parms.up, parms.start, parms.end );
	double planes[3][3];
	for ( int i = 0; i < 3; i++ ) {
		for ( int j = 0; j < 3; j++ ) {
			planes[i][j] = lightProject[i][j];
		}
	}
	double rays[3][3];
	return openq4::LightProfile_ProjectionRays( planes[0], planes[1], planes[2], rays )
		&& openq4::LightProfile_QuantizeShape( &rays[0][0], LIGHT_PROFILE_SHAPE_VALUES, shape );
}

/*
================
R_LightProfiles_Bake

Bakes from the key alone, so that two lights sharing a slot would each have
produced the same image.
================
*/
static bool R_LightProfiles_Bake( const openq4::lightProfile_t &profile, const lightProfileKey_t &key, std::vector<byte> &levels ) {
	const int size = openq4::LIGHT_PROFILE_IMAGE_SIZE;
	const size_t texels = static_cast<size_t>( size ) * size;
	const double scale = openq4::LightProfile_ImageScale( profile, key.intensity, key.referenceCandela );
	std::vector<byte> rgba( texels * 4 );
	openq4::lightProfileFrame_t frame;

	if ( key.byDirection != 0 ) {
		// The luminaire hangs from the light's own up axis.
		const double nadir[3] = { 0.0, 0.0, -1.0 };
		const double c0[3] = { 1.0, 0.0, 0.0 };
		const double radii[3] = { static_cast<double>( key.shape[0] ), static_cast<double>( key.shape[1] ), static_cast<double>( key.shape[2] ) };
		if ( !openq4::LightProfile_FrameFromAxes( nadir, c0, frame ) ) {
			return false;
		}
		openq4::LightProfile_BakePoint( profile, frame, radii, key.rotate, scale, size, rgba.data() );
	} else {
		// It points down the middle of the projection, horizontal angle 0 to the image's right.
		double rays[3][3];
		double middle[3];
		for ( int j = 0; j < 3; j++ ) {
			for ( int i = 0; i < 3; i++ ) {
				rays[i][j] = key.shape[i * 3 + j];
			}
			middle[j] = rays[0][j] + 0.5 * rays[1][j] + 0.5 * rays[2][j];
		}
		if ( !openq4::LightProfile_FrameFromAxes( middle, rays[1], frame ) ) {
			return false;
		}
		openq4::LightProfile_BakeProjection( profile, frame, rays, key.rotate, scale, size, rgba.data() );
	}
	levels.resize( texels );
	for ( size_t i = 0; i < texels; i++ ) {
		levels[i] = rgba[i * 4];
	}
	return true;
}

/*
================
R_LightProfiles_FindSlot

The slot holding `key`, or else one it may be built in: an empty slot, or with
`mayReuse` the one seen least recently among those no frame still draws.
================
*/
static int R_LightProfiles_FindSlot( const lightProfileKey_t &key, const bool mayReuse, bool &found ) {
	int empty = -1;
	int oldest = -1;
	found = false;
	for ( int i = 0; i < LIGHT_PROFILE_SLOTS; i++ ) {
		if ( !slots[i].used ) {
			empty = empty < 0 ? i : empty;
			continue;
		}
		if ( !memcmp( &slots[i].key, &key, sizeof( key ) ) ) {
			found = true;
			return i;
		}
		if ( tr.frameCount - slots[i].lastUsedFrame >= LIGHT_PROFILE_REUSE_FRAMES
				&& ( oldest < 0 || slots[i].lastUsedFrame < slots[oldest].lastUsedFrame ) ) {
			oldest = i;
		}
	}
	return empty >= 0 ? empty : ( mayReuse ? oldest : -1 );
}

static bool R_LightProfiles_ResolveSlot( const idRenderLightLocal *light, const bool mayReuse, idImage *&image, bool &byDirection ) {
	const idMaterial *material = light->lightShader;
	if ( material == NULL || !material->HasLightProfile() || !r_lightProfiles.GetBool() ) {
		return false;
	}
	// A fog or blend light's image is no light, an ambient light has no
	// direction, and a parallel one is infinitely far from its lamp.
	if ( material->IsFogLight() || material->IsBlendLight() || material->IsAmbientLight() || light->parms.parallel ) {
		return false;
	}
	if ( !tr.IsOpenGLRunning() || globalImages == NULL ) {
		return false;
	}
	const char *declinedBy = R_LightProfiles_DeclinedBy();
	if ( declinedBy != NULL ) {
		if ( !warnedBackend ) {
			warnedBackend = true;
			common->Printf( "Light profiles (openQ4LightProfile) are not drawn with %s; their lights keep their own images.\n", declinedBy );
		}
		return false;
	}

	const lightProfileMaterialInfo_t &info = material->GetLightProfileInfo();
	lightProfileFileEntry_t *file = R_LightProfiles_FindFile( info.file );
	if ( file == NULL ) {
		return false;
	}
	lightProfileKey_t key;
	memset( &key, 0, sizeof( key ) );
	key.contentHash = file->contentHash;
	key.intensity = info.intensity;
	key.referenceCandela = info.referenceCandela;
	key.rotate = info.rotate;
	key.byDirection = light->parms.pointLight ? 1 : 0;
	if ( !R_LightProfiles_Shape( light->parms, key.shape ) ) {
		return false;
	}

	bool found = false;
	int slotIndex = R_LightProfiles_FindSlot( key, mayReuse, found );
	if ( !found ) {
		if ( slotIndex < 0 ) {
			if ( mayReuse ) {
				refusedLights++;
				if ( !warnedFull ) {
					warnedFull = true;
					common->Warning( "more than %d different light profile images in view; the rest keep their own images", LIGHT_PROFILE_SLOTS );
				}
			}
			return false;
		}
		const openq4::lightProfile_t *profile = R_LightProfiles_LoadTable( *file );
		if ( profile == NULL ) {
			return false;
		}
		key.contentHash = file->contentHash;
		std::vector<byte> levels;
		if ( !R_LightProfiles_Bake( *profile, key, levels ) ) {
			return false;
		}

		lightProfileSlot_t &slot = slots[slotIndex];
		// The last frame may still be on the render thread with this slot's image.
		R_RenderThread_Sync( "light profile" );
		reusedSlots += slot.used ? 1 : 0;
		slot.used = true;
		slot.key = key;
		slot.file = info.file;
		slot.levels.swap( levels );
		if ( slot.image == NULL ) {
			slot.image = globalImages->ImageFromFunction( va( "%s%02d", LIGHT_PROFILE_IMAGE_PREFIX, slotIndex ), R_LightProfiles_GenerateImage );
		} else {
			R_LightProfiles_GenerateImage( slot.image );
		}
		bakedImages++;
	}

	lightProfileSlot_t &slot = slots[slotIndex];
	if ( mayReuse || !found ) {
		// A light that is only updated, out of view, does not hold on to its slot.
		slot.lastUsedFrame = tr.frameCount;
	}
	if ( slot.image != NULL && !slot.image->IsLoaded() ) {
		// purged with every other image and not reloaded
		R_RenderThread_Sync( "light profile" );
		R_LightProfiles_GenerateImage( slot.image );
	}
	if ( slot.image == NULL || !slot.image->IsLoaded() ) {
		return false;
	}
	image = slot.image;
	byDirection = key.byDirection != 0;
	return true;
}

bool R_LightProfiles_Resolve( const idRenderLightLocal *light, idImage *&image, bool &byDirection ) {
	image = NULL;
	byDirection = false;
	return R_LightProfiles_ResolveSlot( light, true, image, byDirection );
}

void R_LightProfiles_Precache( const idRenderLightLocal *light ) {
	idImage *image = NULL;
	bool byDirection = false;
	if ( light != NULL && light->lightShader != NULL && light->lightShader->HasLightProfile() ) {
		R_LightProfiles_ResolveSlot( light, false, image, byDirection );
	}
}

bool R_LightProfiles_AnyByDirection( void ) {
	for ( const lightProfileSlot_t &slot : slots ) {
		if ( slot.used && slot.key.byDirection != 0 ) {
			return true;
		}
	}
	return false;
}

static void R_LightProfiles_ForgetFiles( void ) {
	files.clear();
	warnedFull = false;
	warnedFiles = false;
	warnedBackend = false;
}

void R_LightProfiles_BeginLevelLoad( void ) {
	R_LightProfiles_ForgetFiles();
	for ( int i = 0; i < LIGHT_PROFILE_SLOTS; i++ ) {
		slots[i].used = false;
	}
}

/*
================
R_LightProfiles_Shutdown

The image manager frees the images themselves.
================
*/
void R_LightProfiles_Shutdown( void ) {
	R_LightProfiles_ForgetFiles();
	files.shrink_to_fit();
	for ( int i = 0; i < LIGHT_PROFILE_SLOTS; i++ ) {
		slots[i].used = false;
		slots[i].image = NULL;
		slots[i].lastUsedFrame = 0;
		slots[i].file.Clear();
		std::vector<byte>().swap( slots[i].levels );
	}
	bakedImages = 0;
	reusedSlots = 0;
	refusedLights = 0;
}

/*
================
R_LightProfiles_List_f

listLightProfiles [write <directory>]
================
*/
void R_LightProfiles_List_f( const idCmdArgs &args ) {
	const char *declinedBy = tr.IsOpenGLRunning() ? R_LightProfiles_DeclinedBy() : "no renderer";
	common->Printf( "Light profiles: %s%s\n", r_lightProfiles.GetBool() ? "on" : "off (r_lightProfiles 0)",
		declinedBy != NULL ? va( ", not drawn with %s", declinedBy ) : "" );
	for ( size_t i = 0; i < files.size(); i++ ) {
		common->Printf( "  file %s: %s\n", files[i]->name.c_str(), files[i]->summary.c_str() );
	}

	const bool write = !idStr::Icmp( args.Argv( 1 ), "write" ) && args.Argc() == 3;
	const int size = openq4::LIGHT_PROFILE_IMAGE_SIZE;
	int used = 0;
	for ( int i = 0; i < LIGHT_PROFILE_SLOTS; i++ ) {
		const lightProfileSlot_t &slot = slots[i];
		if ( !slot.used ) {
			continue;
		}
		used++;
		common->Printf( "  image %02d %s %s intensity %g candela %g rotate %g last frame %d shape", i,
			slot.key.byDirection != 0 ? "point" : "projected", slot.file.c_str(), slot.key.intensity, slot.key.referenceCandela,
			slot.key.rotate, slot.lastUsedFrame );
		for ( int j = 0; j < ( slot.key.byDirection != 0 ? 3 : LIGHT_PROFILE_SHAPE_VALUES ); j++ ) {
			common->Printf( " %d", slot.key.shape[j] );
		}
		common->Printf( "\n" );
		if ( write && slot.levels.size() == static_cast<size_t>( size ) * size ) {
			idTempArray<byte> rgba( size * size * 4 );
			for ( int j = 0; j < size * size; j++ ) {
				rgba[j * 4 + 0] = rgba[j * 4 + 1] = rgba[j * 4 + 2] = slot.levels[j];
				rgba[j * 4 + 3] = 255;
			}
			R_WriteTGA( va( "%s/lightprofile%02d.tga", args.Argv( 2 ), i ), rgba.Ptr(), size, size );
		}
	}
	common->Printf( "  %d of %d images in use, %d baked, %d reused, %d requests refused, %d of %d candela values held\n",
		used, LIGHT_PROFILE_SLOTS, bakedImages, reusedSlots, refusedLights, R_LightProfiles_HeldValues(), LIGHT_PROFILE_TABLE_VALUES );
}

/*
================
R_LightProfiles_Reload_f

Reads every file again and rebuilds the images as lights ask for them. A slot
of unchanged content is found by its key and stays.
================
*/
void R_LightProfiles_Reload_f( const idCmdArgs & ) {
	R_LightProfiles_ForgetFiles();
	common->Printf( "Light profile files will be read again.\n" );
}

void R_LightProfiles_SelfTest_f( const idCmdArgs & ) {
	const bool parser = R_LightProfileMaterialParserSelfTest();
	common->Printf( "RendererLightProfile self-test: material parser %s\n", parser ? "passed" : "FAILED" );
}
