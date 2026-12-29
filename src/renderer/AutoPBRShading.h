// Copyright (C) 2026 DarkMatter Productions
// The shading terms automatic PBR materials add to the native PBR kernel.
#ifndef OPENQ4_AUTO_PBR_SHADING_H
#define OPENQ4_AUTO_PBR_SHADING_H

// One text for the native numerical test, the GLSL the OpenGL owner builds and
// the offline Vulkan shaders, exactly like PBRMath.h, whose functions it uses.
// It holds no renderer state and no classification policy.
#define OPENQ4_AUTO_PBR_INLINE
#define OPENQ4_AUTO_PBR_FUNCTIONS \
/* Directional micro-shadowing of direct light by an occlusion map. AO is    \
   read as the opening of a cone around the normal: a direction outside it   \
   loses the light, over a soft edge, so grazing light darkens the crevices  \
   that a head-on light still reaches. Unoccluded texels never change. */    \
OPENQ4_AUTO_PBR_INLINE float AutoPBRMicroShadow(float ao, float NoL) { \
    float a = PBRClamp(ao, 0.0, 1.0); \
    return PBRClamp(NoL + 2.0 * a * a - 1.0, 0.0, 1.0); \
} \
/* What one F0 channel mirrors of a lit surface's surroundings, per unit of  \
   irradiance. Stock maps carry no reflection probes and their point lights  \
   do not bounce, so a conductor beside a light would show its highlight on  \
   black. The irradiance that reaches the surface also reaches the room      \
   around it: read as a uniform environment of radiance E / pi, scaled by    \
   the material's reflection value, it is what the metal has to mirror. */   \
OPENQ4_AUTO_PBR_INLINE float AutoPBRSurroundings(float f0, float NoV, float perceptualRoughness, \
        float ao, float reflection) { \
    return PBRClamp(reflection, 0.0, 1.0) * PBRUniformEnvironmentSpecular(f0, NoV, perceptualRoughness) \
        * PBRMultiBounceAO(PBRSpecularOcclusion(NoV, ao, perceptualRoughness), f0) / 3.141592653589793; \
}

#ifdef __cplusplus
#include "PBRMath.h"
#define OPENQ4_AUTO_PBR_STRING_IMPL(...) #__VA_ARGS__
#define OPENQ4_AUTO_PBR_STRING(...) OPENQ4_AUTO_PBR_STRING_IMPL(__VA_ARGS__)
static const char OPENQ4_AUTO_PBR_GLSL[] =
    OPENQ4_AUTO_PBR_STRING(OPENQ4_AUTO_PBR_FUNCTIONS);
#undef OPENQ4_AUTO_PBR_STRING
#undef OPENQ4_AUTO_PBR_STRING_IMPL

#undef OPENQ4_AUTO_PBR_INLINE
#define OPENQ4_AUTO_PBR_INLINE inline
namespace openq4PBRMath {
OPENQ4_AUTO_PBR_FUNCTIONS
}
#else
OPENQ4_AUTO_PBR_FUNCTIONS
#endif

#endif
