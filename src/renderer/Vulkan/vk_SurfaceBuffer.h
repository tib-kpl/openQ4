// Copyright (C) 2026 DarkMatter Productions
#ifndef __VK_SURFACEBUFFER_H__
#define __VK_SURFACEBUFFER_H__

// The surface buffer (REN-23) on Vulkan: what a pass outside its owner reads.
// Include after vk_ExecutorHooks.h.

#include "../SurfaceBuffer.h"

typedef struct vkSurfaceBufferView_s {
	surfaceBufferView_t	base;
	// View depth of the world (-1 where nothing was drawn), R32F, view sized at
	// texel 0,0 with rows bottom to top, and its prefiltered levels.
	// A set of VK_Exec_SingleImageSetLayout, good for this frame.
	VkDescriptorSet		linearDepth;
	VkImageView			linearDepthView;
	VkSampler			linearDepthSampler;
	int					depthLevels;		// above level 0
} vkSurfaceBufferView_t;

// The buffer of a view, from its depth fill until the next view's. False when
// the view was drawn without one (surfaceBufferInfo names the reason). Its
// images stay in SHADER_READ_ONLY_OPTIMAL.
bool			VK_SurfaceBuffer_Get( const viewDef_t *viewDef, vkSurfaceBufferView_t &out );

// ---- vk_GuiExecutor.cpp drives the owner through these

void			VK_SurfaceBuffer_BeginFrame( int slot );
// The images, while the image manager still has them; then everything else.
void			VK_SurfaceBuffer_FreeImages( void );
void			VK_SurfaceBuffer_Shutdown( void );
// Before a view's depth fill. True when that fill is to write the buffer as
// well: every draw of it then binds through BindPrepassDraw, up to EndPrepass.
bool			VK_SurfaceBuffer_BeginPrepass( const viewDef_t *viewDef, drawSurf_t **drawSurfs, int numDrawSurfs );
// Pipeline, images and constants of one depth-fill draw; stage is its
// alpha-tested stage, -1 for a solid one.
void			VK_SurfaceBuffer_BindPrepassDraw( VkCommandBuffer cmd, const drawSurf_t *surf, int stage, const float mvp[ 16 ] );
void			VK_SurfaceBuffer_EndPrepass( void );
// After the depth fill. True when the view's occlusion field came from the
// buffer; false leaves it to VK_PostProcess_PrepareSSAOField. The caller
// re-establishes its draw state when stateChanged.
bool			VK_SurfaceBuffer_DrawView( const viewDef_t *viewDef, drawSurf_t **drawSurfs, int numDrawSurfs, bool &stateChanged );
// The view's reflections over its lit opaque scene; true when they are in it.
// The caller re-establishes its draw state when stateChanged. False leaves them
// to the presentation tail (r_rendererSSR without the buffer).
bool			VK_SurfaceBuffer_DrawReflections( const viewDef_t *viewDef, bool &stateChanged );
bool			VK_SurfaceBuffer_DrewReflections( const viewDef_t *viewDef );
// r_surfaceBufferDebug over the lit view; true when it drew.
bool			VK_SurfaceBuffer_DrawDebug( const viewDef_t *viewDef );

// ---- vk_GuiExecutor.cpp: the surface image over the active target's depth

bool			VK_Exec_PushSurfaceAttachment( idImage *image, bool beside );
bool			VK_Exec_PopSurfaceAttachment( void );

// ---- vk_PostProcess.cpp: the occlusion field and what it is made from

// View-sized depth copies: the world without the view weapon and other models
// the snapshot leaves out, everything, and the classic surfaces alone in a
// view native PBR shares (else NULL).
bool			VK_PostProcess_SurfaceDepths( const viewDef_t *viewDef, idImage *&world, idImage *&finished, idImage *&classic );
VkShaderModule	VK_PostProcess_FullscreenVertex( void );
idRenderTexture *VK_PostProcess_SurfaceFieldTarget( int width, int height );
void			VK_PostProcess_PublishSurfaceField( const viewDef_t *viewDef, bool flip, bool bent );
idImage *		VK_PostProcess_SurfaceFieldImage( const viewDef_t *viewDef );
void			VK_PostProcess_ReleaseSurfaceField( void );
// The field also holds bent normals (SURFACE_AO_FIELD in surface_ao.glsl).
bool			VK_PostProcess_SSAOFieldBent( const viewDef_t *viewDef );

#endif /* !__VK_SURFACEBUFFER_H__ */
