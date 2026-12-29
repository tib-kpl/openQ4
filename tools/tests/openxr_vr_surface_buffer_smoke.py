#!/usr/bin/env python3
"""The surface buffer (REN-23) in VR against the openQ4 OpenXR test runtime
(requires numpy, Pillow, a staged client built with OpenXR, and retail assets).

Both eyes are main views, so each fills the buffer and keeps an occlusion
history of its own. With game time stopped in storage2 the smoke captures the
occlusion each eye shows without the buffer, with it, with its history, and
without it again, and requires for each eye:

- the buffer changes the occlusion, where there is any about as much in one eye
  as in the other (the eyes are off-axis, so they see different walls);
- the history leaves it as it is without one: eyes that read each other's
  history, from a camera 6.4 cm away, would drift apart or reject every texel;
- turning the buffer off gives the first picture back;
- the reflections alone (r_surfaceBufferDebug 12) show in both eyes, and their
  history leaves them as one frame has them.

`surfaceBufferInfo` must report the buffer and its history on, and the log no
OpenGL error or Vulkan validation message.
"""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import re
import subprocess

from mp_round_remote_smoke import verify_runtime_is_current

ROOT = Path(__file__).resolve().parents[2]
MAP, POSE = "game/storage2", "-656 1264 -2688 0 0 0"
STEPS = (
    ("gtao", ("r_surfaceBuffer 0", "r_gtaoTemporal 0")),
    ("surface", ("r_surfaceBuffer 1",)),
    ("history", ("r_gtaoTemporal 1",)),
    ("again", ("r_surfaceBuffer 0", "r_gtaoTemporal 0")),
    ("one_frame", ("r_surfaceBuffer 1", "r_ssao 0", "r_ssaoDebug 0", "r_rendererSSR 1", "r_surfaceBufferDebug 12",
                   "r_screenReflectionTemporal 0")),
    ("reflections", ("r_screenReflectionTemporal 1",)),
)
ERRORS = re.compile(r"Validation Error|VUID-|GL_INVALID_|GL_OUT_OF_MEMORY|^ERROR:|failed to link", re.IGNORECASE)


def occlusion_images(text: str, step: str) -> tuple[int, ...]:
    """The bytes reported at a step and the size its occlusion was drawn at."""
    state = text.partition(f"VR_SURFACE_{step}")[2][:900]
    found = re.search(r", (\d+) bytes.*?occlusion drawn (\d+)x(\d+)", state, re.DOTALL)
    assert found, f"no occlusion reported:\n{state}"
    return tuple(map(int, found.groups()))


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--basepath", type=Path, required=True, help="installed retail Quake 4 assets")
    parser.add_argument("--runtime-dir", type=Path, default=ROOT / ".install")
    parser.add_argument("--build-dir", type=Path, default=ROOT / "builddir",
                        help="build directory holding openq4_xr_test_runtime.json")
    parser.add_argument("--output-dir", type=Path, default=ROOT / ".tmp/openxr-vr-surface-buffer-smoke")
    parser.add_argument("--timeout", type=int, default=240)
    parser.add_argument("--render-api", choices=("gl", "vulkan"), default="gl")
    options = parser.parse_args()
    import numpy as np
    from PIL import Image

    staged = options.runtime_dir.resolve()
    executable = "openQ4-client_x64.exe" if os.name == "nt" else "openQ4-client_x64"
    manifest = (options.build_dir / "openq4_xr_test_runtime.json").resolve()
    if not (staged / executable).is_file() or not options.basepath.is_dir():
        parser.error("a staged client and installed Quake 4 assets are required")
    if not manifest.is_file():
        parser.error(f"the OpenXR test runtime is not built: {manifest}")
    verify_runtime_is_current(staged, executable)
    profile = options.output_dir.resolve() / options.render_api
    if profile.exists():
        parser.error(f"refusing to reuse {profile}")
    game = profile / "baseoq4"
    game.mkdir(parents=True)

    settle = ["wait 3", "waitMsec 400", "wait 3"]
    commands = ["waitMsec 2000", "god", "notarget", "noclip", f"setviewpos {POSE}", "g_stopTime 1", "waitMsec 500"]
    script = []
    for name, settings in STEPS:
        commands += [*settings, "wait 40", f"echo VR_SURFACE_{name}", "surfaceBufferInfo", f"condump vr_marker_{name}.txt", *settle]
        script.append(f"when {game / f'vr_marker_{name}.txt'} capture {profile / f'xr_{name}'}")
    commands += ["echo VR_SURFACE_COMPLETE", "quit"]
    (game / "surface_buffer_vr.cfg").write_text("\n".join(commands) + "\n", encoding="utf-8")
    (profile / "xr_script.txt").write_text("\n".join(script) + "\n", encoding="utf-8")
    settings = {
        "in_mouse": "0", "in_joystick": "0", "r_fullscreen": "0", "r_borderless": "0", "r_borderlessDefaultMigrated": "1",
        "r_hiddenWindow": "1", "r_windowWidth": "1280", "r_windowHeight": "720", "r_mode": "-1",
        "r_customWidth": "1280", "r_customHeight": "720", "r_swapInterval": "0", "com_maxfps": "60",
        "win_allowMultipleInstances" if os.name == "nt" else "sys_allowMultipleInstances": "1",
        "fs_game": "baseoq4", "fs_basepath": str(options.basepath.resolve()), "fs_savepath": str(profile), "fs_devpath": str(profile),
        "logFile": "2", "logFileName": "logs/openq4.log",
        "g_autoExecAfterMapLoad": "surface_buffer_vr.cfg", "g_autoExecAfterMapLoadDelayMs": "1000",
        "g_autoSkipCinematics": "1", "com_skipLoadingContinue": "1", "com_loadingContinueAutoAdvance": "1",
        "com_allowConsole": "1", "s_noSound": "1", "ui_showGun": "0", "g_showHud": "0",
        "vr_enable": "1", "vr_setupDone": "1", "vr_debug": "1", "vr_aimMode": "1", "vr_roomScale": "0", "vr_aimLaser": "0",
        "vr_comfortVignette": "0", "r_temporalAA": "0", "r_multiSamples": "0", "r_postAA": "0", "r_bloom": "0",
        "r_ssao": "1", "r_ssaoMethod": "2", "r_ssaoDebug": "1",
        "r_vkValidation": "1" if options.render_api == "vulkan" else "0", "r_ignoreGLErrors": "0",
        "r_renderApi": options.render_api,
    }
    command = [str(staged / executable)]
    for key, value in settings.items():
        command += ["+set", key, value]
    command += ["+map", MAP]
    (profile / "command.json").write_text(json.dumps(command, indent=2), encoding="utf-8")
    environment = {k: v for k, v in os.environ.items() if not k.startswith("OPENQ4_XR_TEST_")}
    environment.update({"XR_RUNTIME_JSON": str(manifest), "OPENQ4_XR_TEST_EYE_SIZE": "800x880",
                        "OPENQ4_XR_TEST_RATE": "60", "OPENQ4_XR_TEST_LOG": str(profile / "xr.jsonl"),
                        "OPENQ4_XR_TEST_SCRIPT": str(profile / "xr_script.txt")})
    with (profile / "process.log").open("w", encoding="utf-8") as log:
        result = subprocess.run(command, cwd=staged, stdout=log, stderr=subprocess.STDOUT, env=environment, timeout=options.timeout)
    text = (game / "logs/openq4.log").read_text(encoding="utf-8", errors="replace")
    assert result.returncode == 0 and "VR_SURFACE_COMPLETE" in text, "the smoke did not complete"
    assert "OpenXR: presenting to the headset" in text, "the session never began"
    errors = [line for line in text.splitlines() if ERRORS.search(line)]
    assert not errors, f"{len(errors)} error lines, first: {errors[0][:240]}"
    state = text.partition("VR_SURFACE_history")[2][:900]
    assert re.search(r"surface buffer: \w+: drawn", state) and "history on" in state, f"no buffer with a history:\n{state}"

    state = text.partition("VR_SURFACE_reflections")[2][:900]
    assert re.search(r"reflection drawn \d+x\d+, history on", state), f"no reflections with a history:\n{state}"

    # Four half-float images of history for each eye.
    without, width, height = occlusion_images(text, "surface")
    assert occlusion_images(text, "history")[0] - without == 2 * 4 * width * height * 8, "the memory reported is not both eyes'"

    def eye(name: str, side: str):
        with Image.open(profile / f"xr_{name}_{side}.tga") as image:
            return np.asarray(image.convert("L"), dtype=np.float64)

    report = {}
    for side in ("left", "right"):
        gtao, surface, history, again, frame, reflections = (eye(name, side) for name, _ in STEPS)
        assert gtao.mean() > 64.0, f"the {side} eye shows no occlusion view"
        open_level = float(np.median(gtao))
        occluded = np.minimum(surface, gtao) < open_level - 2.0
        report[side] = {"occluded": float(occluded.mean()), "changedOccluded": float(np.abs(surface - gtao)[occluded].mean()),
                        "changed": float(np.abs(surface - gtao).mean()), "history": float(np.abs(history - surface).mean()),
                        "restored": float(np.abs(again - gtao).mean()), "reflections": float(frame.mean()),
                        "reflectionHistory": float(np.abs(reflections - frame).mean())}
    print(json.dumps(report, indent=1))
    (profile / "report.json").write_text(json.dumps(report, indent=1) + "\n", encoding="utf-8")
    left, right = report["left"], report["right"]
    for side, row in report.items():
        assert row["changed"] > 0.5, f"the buffer changed nothing in the {side} eye"
        assert row["restored"] < 0.05, f"the {side} eye did not return to the picture without the buffer"
        assert row["history"] < 0.5 * row["changed"], f"the {side} eye's history moved its occlusion"
        assert row["reflections"] > 0.5, f"the {side} eye shows no reflections"
        assert row["reflectionHistory"] < 0.25 * row["reflections"], f"the {side} eye's history moved its reflections"
    assert max(left["changedOccluded"], right["changedOccluded"]) < 1.5 * min(left["changedOccluded"], right["changedOccluded"]), \
        "the eyes disagree on the buffer"
    print(f"OpenXR VR surface buffer smoke ({options.render_api}): PASS; evidence={profile}")


if __name__ == "__main__":
    main()
