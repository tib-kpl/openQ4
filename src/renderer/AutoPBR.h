// Copyright (C) 2026 DarkMatter Productions
#ifndef OPENQ4_AUTO_PBR_H
#define OPENQ4_AUTO_PBR_H

#include "AutoPBRCore.h"

// Automatic PBR for classic materials (REN-28). r_pbrInferFromLegacyMaterials
// gives stock materials PBR values from a rule table; r_pbrSidecarMaps uses
// _orm, _rmao and _ao images found beside a diffuse map. The parsed material
// then carries an ordinary pbrInfo block (Material.h), which the native owners
// of both backends draw. Both settings are off by default, and nothing here
// looks at a file or changes a material while they are.
//
// The settings are latched: a parse sees the state of the last frame start or
// level load, never a value that changed halfway through a load.

class idMaterial;
class idCmdArgs;

typedef struct autoPBRResult_s {
	openq4::autopbr::Decision	decision;
	unsigned int				sidecars;		// openq4::autopbr::SidecarBit
	bool						sidecarNamesTooLong;	// maps were found but do not fit one image name, and count as absent
	unsigned long long			signature;
	char						ormProgram[openq4::autopbr::MAX_IMAGE_PROGRAM_LENGTH + 1];	// image program of the sidecar data, "" without
} autoPBRResult_t;

// True while a parse should look for automatic PBR.
bool	R_AutoPBR_Active( void );
// The decision for a material of this shape (openq4::autopbr::Eligible and
// StageProperties) and diffuse map. Uses and fills the sidecar cache.
void	R_AutoPBR_Decide( const idMaterial &material, openq4::autopbr::Decline eligible, unsigned int stageProperties,
			const char *diffuseName, autoPBRResult_t &out );

// Look for the sidecars of one diffuse map, or of all of them, again.
void	R_AutoPBR_ForgetSidecars( const char *diffuseName );
void	R_AutoPBR_BeginLevelLoad( void );
// An already parsed material was parsed again on the console's request.
void	R_AutoPBR_LiveReload( const char *diffuseName );
// Start of a frame: apply changed settings, rules and sidecars to the parsed
// materials.
void	R_CheckAutoPBR( void );

void	R_AutoPBR_f( const idCmdArgs &args );
void	R_AutoPBR_PrintGfxInfo( void );

#endif
