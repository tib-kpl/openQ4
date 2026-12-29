#ifndef OPENQ4_LIGHT_PROFILES_H
#define OPENQ4_LIGHT_PROFILES_H

/*
================================================================================

	Photometric light profiles

	A light material with an openQ4LightProfile block names an LM-63 file.  For
	every light drawn with it this module supplies the image that takes the place
	of the image of the material's light stages, and of their texture matrices:

	- a projected light gets a projection baked for its own frustum, looked up by
	  the light's s/t planes like any other;
	- a point light gets an image addressed by direction.  Whoever draws it has to
	  use the lookup of LightProfile_PointImageUV (viewLight_t::profileByDirection)
	  or fall back to the stage's own image.

	Images are shared between lights of the same file, options and shape.  They
	live in a fixed set of slots, reused least recently seen first.

================================================================================
*/

class idCmdArgs;
class idImage;
class idRenderLightLocal;

// Finds or builds the image of one light. False when the light keeps its
// stages' own images: no profile, r_lightProfiles 0, a renderer or a kind of
// light without support, an unusable file, or no free slot this frame. Front
// end only.
bool	R_LightProfiles_Resolve( const idRenderLightLocal *light, idImage *&image, bool &byDirection );

// Builds the image of a light that was just added while a level loads, so that
// the file is not read and baked in the first frame that shows the light.
void	R_LightProfiles_Precache( const idRenderLightLocal *light );

// Whether an image looked up by direction is in use, on this level so far.
bool	R_LightProfiles_AnyByDirection( void );

// Every file is read again for the new level, under whatever pure server rules
// hold by then, and every slot is free again.
void	R_LightProfiles_BeginLevelLoad( void );
void	R_LightProfiles_Shutdown( void );

void	R_LightProfiles_List_f( const idCmdArgs &args );
void	R_LightProfiles_Reload_f( const idCmdArgs &args );
void	R_LightProfiles_SelfTest_f( const idCmdArgs &args );

#endif /* !OPENQ4_LIGHT_PROFILES_H */
