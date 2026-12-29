#!/usr/bin/env python3
"""Pin the photometric light profile contract (REN-30).

A point light's profile is drawn by a dozen shaders, on two backends. They only
agree while each uses the lookup of LightProfile_PointImageUV and each caller
says when to use it, so this compares those copies with the core and with each
other. It also pins what keeps the feature opt-in and pure: the namespaced
keyword, one reader through the game's file system, and rereading per level.
"""
from __future__ import annotations

import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
RENDERER = ROOT / "src" / "renderer"
SHADERS = RENDERER / "Vulkan" / "shaders"
GLPROGS = ROOT / "content" / "baseoq4" / "pak0" / "glprogs"

# Every hand-written copy of the lookup.
LOOKUPS = (
    GLPROGS / "material_interaction.fs",
    GLPROGS / "shadow_interaction.fs",
    GLPROGS / "shadow_point_interaction.fs",
    RENDERER / "ModernClassicLightingGLSL.h",
    RENDERER / "ModernGLShaderLibrary.cpp",
    RENDERER / "draw_volumetric.cpp",
    SHADERS / "light_profile.glsl",
)
# Every Vulkan light evaluation takes it from light_profile.glsl.
USERS = (
    SHADERS / "interaction_light.glsl",
    SHADERS / "volumetric_inject.glsl",
    SHADERS / "clustered_interaction_common.glsl",
    SHADERS / "rt_common.glsl",
)
ATTENUATION = (
    SHADERS / "interaction.frag",
    SHADERS / "interaction_shadow.frag",
    SHADERS / "interaction_shadow_point.frag",
    SHADERS / "interaction_rt_shadow.glsl",
    SHADERS / "pbr_direct.glsl",
)


def read(path: Path) -> str:
    return path.read_text(encoding="utf-8")


def compact(text: str) -> str:
    return re.sub(r"[\s\"\\]+", "", text.replace("\\n", ""))


def require(path: Path, needle: str, why: str) -> None:
    if compact(needle) not in compact(read(path)):
        raise AssertionError(f"{path.relative_to(ROOT).as_posix()}: {why} (missing {needle!r})")


def main() -> None:
    core = read(RENDERER / "LightProfileCore.h")
    size = int(re.search(r"LIGHT_PROFILE_IMAGE_SIZE\s*=\s*(\d+)", core).group(1))
    scale, bias = (size - 1) / size, 0.5 / size
    for path in LOOKUPS:
        text = compact(read(path))
        for needle, why in (("*0.15915494309+0.5", "the turn is 1 / 2 pi"), ("*0.31830988618", "the half turn is 1 / pi"),
                            (f"*{scale:.8f}+{bias:.9f}", f"the texel centres of a {size} image"),
                            ("-box.z", "the image starts at the nadir")):
            if needle not in text:
                raise AssertionError(f"{path.relative_to(ROOT).as_posix()}: {why} (missing {needle!r})")
    for path in USERS:
        require(path, "LightProfileImageUV(", "uses the shared lookup")
    for path in ATTENUATION:
        require(path, "InteractionLightAttenuation()", "takes the light from interaction_light.glsl")

    # Who tells the shaders.
    require(RENDERER / "tr_light.cpp", "R_LightProfiles_Resolve(", "the front end resolves each view light")
    for name in ("RayTracingScene.cpp",):
        require(RENDERER / name, "R_LightProfiles_Resolve(", "lights beyond the view are resolved too")
    for name in ("tr_render.cpp", "ModernClusteredLighting.cpp", "VolumetricLighting.cpp", "ClassicInteractionDomain.cpp"):
        text = read(RENDERER / name)
        if "R_LightProfileImage(" not in text and "R_LightDrawsByDirection(" not in text and "profileByDirection" not in text:
            raise AssertionError(f"{name}: a light path ignores the profile")
    cpp_flag = re.search(r"VK_CLUSTERED_LIGHT_FLAG_BY_DIRECTION\s*=\s*([^,;]+)[,;]", read(RENDERER / "Vulkan" / "VulkanClusteredMath.h"))
    glsl_flag = re.search(r"kLightFlagByDirection\s*=\s*([^;]+);", read(SHADERS / "clustered_interaction_common.glsl"))
    def value(text: str) -> int:
        a, b = re.search(r"(\d+)u?\s*<<\s*(\d+)", text).groups()
        return int(a) << int(b)
    assert cpp_flag and glsl_flag and value(cpp_flag.group(1)) == value(glsl_flag.group(1)), "the clustered light flag differs"

    # The modern OpenGL path keeps the lookup out of the programs that draw every
    # other light, so that those do not depend on it on any driver.
    library = read(RENDERER / "ModernGLShaderLibrary.cpp").replace("\r\n", "\n")
    ordinary, variants = re.subn(r"\n\tif \( lightProfiles \) \{\n.*?\n\t\}\n", "\n", library, flags=re.S)
    if variants != 3 or "LIGHT_FLAG_BY_DIRECTION" in ordinary or "0.15915494309" in ordinary:
        raise AssertionError("ModernGLShaderLibrary.cpp: ordinary programs carry the light profile lookup")
    classic = read(RENDERER / "ModernClassicLightingGLSL.h").replace("\r\n", "\n")
    ordinary, variants = re.subn(r'modernClassicLightingByDirection = R"GLSL\(.*?\)GLSL"', "", classic, flags=re.S)
    if variants != 1 or "0.15915494309" in ordinary:
        raise AssertionError("ModernClassicLightingGLSL.h: the ordinary program carries the light profile lookup")
    require(RENDERER / "ModernGLExecutor.cpp", "if ( R_LightDrawsByDirection( light ) ) { return false; }",
            "the single-pass programs know the planar lookup only")

    # Opt-in, bounded and pure.
    require(RENDERER / "Material.cpp", 'token.Icmp( "openQ4LightProfile" )', "the keyword carries the openQ4 name")
    loader = read(RENDERER / "LightProfiles.cpp")
    for forbidden in ("OpenExplicitFileRead", "RelativePathToOSPath", "fopen", "ifstream", "fs_devpath", "fs_savepath"):
        if forbidden in loader:
            raise AssertionError(f"LightProfiles.cpp: {forbidden} goes around the pure server rules")
    if loader.count("fileSystem->OpenFileRead(") != 1:
        raise AssertionError("LightProfiles.cpp: one place reads profile files")
    require(RENDERER / "RenderSystem_init.cpp", "R_LightProfiles_BeginLevelLoad();", "files are read again for every level")
    require(RENDERER / "RenderSystem_init.cpp", "R_LightProfiles_Shutdown();", "images end with the renderer")
    for limit in ("LIGHT_PROFILE_SLOTS", "LIGHT_PROFILE_FILES", "LIGHT_PROFILE_TABLE_VALUES"):
        if not re.search(rf"{limit}\s*=\s*[\d *]+;", loader):
            raise AssertionError(f"LightProfiles.cpp: {limit} bounds the cache")
    # A file is read for its name even when no new image comes of it, so the
    # limit holds only if it is applied where a table arrives.
    reads = re.findall(r"\n\t+R_LightProfiles_ReadFile\( [^;]+;((?:[^\n]*\n){3})", loader)
    if len(reads) != 2 or not all("R_LightProfiles_DropTables(" in after for after in reads):
        raise AssertionError("LightProfiles.cpp: a candela table is read without applying the memory limit")
    print("light_profile_contract: ok")


if __name__ == "__main__":
    main()
