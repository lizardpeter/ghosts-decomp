#!/usr/bin/env python3
"""Build and run the tests of the enhanced build's Vulkan device layer (enhanced/gfx_vk) on this machine's Vulkan,
and compile the device for the game's target (x86_64-pc-windows-msvc, tools/build_recon.py's flags) with its Win32
platform file, since the enhanced DLL does not link it until switch-over.

    python3 tests/vulkan/run.py [--no-validation]

Needs clang++, glslangValidator (for the tests' own GLSL shaders: the game's are converted from its DXBC, never
compiled from GLSL) and a Vulkan 1.3 driver; CI uses Mesa's software driver (lavapipe). The renderer sources are the
ones the game DLL is built from; only the operating-system file differs (tests/vulkan/platform_host.cpp).
Fails on a failed check or on any error from the Khronos validation layer (synchronization validation on), which must be installed unless
--no-validation is given.
"""
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
HERE = Path(__file__).resolve().parent
OUT = ROOT / "build" / "vulkan-tests"
SOURCES = ["vk_api.cpp", "vk_device.cpp", "vk_resources.cpp", "vk_pipeline.cpp", "gfx_device.cpp", "vk_format.cpp",
           "vk_objects.cpp", "vk_cmdlist.cpp", "dxbc_spirv.cpp"]


def compile_for_game():
    """Every enhanced/gfx_vk source, compiled as the enhanced build compiles enhanced/ (not linked)."""
    import importlib.util
    spec = importlib.util.spec_from_file_location("build_recon", ROOT / "tools" / "build_recon.py")
    build_recon = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(build_recon)
    out = OUT / "win64"
    out.mkdir(parents=True, exist_ok=True)
    for src in sorted((ROOT / "enhanced" / "gfx_vk").glob("*.cpp")):
        subprocess.run(["clang++", "-std=c++17", f"-I{ROOT / 'enhanced' / 'include'}", *build_recon.CFLAGS, "-c", src,
                        "-o", out / (src.stem + ".obj")], check=True)
    print("win64: compiled")


def main():
    validation = "--no-validation" not in sys.argv
    OUT.mkdir(parents=True, exist_ok=True)
    compile_for_game()
    for shader in sorted((HERE / "shaders").iterdir()):
        name = shader.name.replace(".", "_")
        subprocess.run(["glslangValidator", "-V", "--quiet", "--vn", name, "-o", OUT / f"{shader.name}.h", shader],
                       check=True)
    exe = OUT / "test_device"
    subprocess.run(["clang++", "-std=c++17", "-O1", "-g", "-Wall", "-Werror", "-fno-exceptions",
                    f"-I{ROOT / 'include'}", f"-I{ROOT / 'enhanced' / 'include'}", f"-I{ROOT / 'enhanced' / 'gfx_vk'}",
                    f"-I{OUT}",
                    *[ROOT / "enhanced" / "gfx_vk" / s for s in SOURCES],
                    HERE / "platform_host.cpp", HERE / "test_device.cpp", "-ldl", "-o", exe], check=True)
    subprocess.run([sys.executable, HERE / "engine_shaders.py", OUT / "engine_shaders.h"], check=True)
    subprocess.run([sys.executable, HERE / "compute_shaders.py", OUT / "compute_shaders.h"], check=True)
    engine = OUT / "test_engine"
    subprocess.run(["clang++", "-std=c++17", "-O1", "-g", "-Wall", "-Werror", "-fno-exceptions", "-DIW6_VULKAN",
                    f"-I{ROOT / 'include'}", f"-I{ROOT / 'enhanced' / 'include'}", f"-I{ROOT / 'enhanced' / 'gfx_vk'}",
                    f"-I{OUT}",
                    *[ROOT / "enhanced" / "gfx_vk" / s for s in [*SOURCES, "vk_engine.cpp"]],
                    HERE / "platform_host.cpp", HERE / "test_engine.cpp", "-ldl", "-o", engine], check=True)
    if validation:
        layers = subprocess.run(["vulkaninfo", "--summary"], capture_output=True, text=True).stdout
        if "VK_LAYER_KHRONOS_validation" not in layers:
            sys.exit("the Khronos validation layer is not installed (vulkan-validationlayers), or pass --no-validation")
    # synchronization validation too: the hazards between commands that a GPU, unlike lavapipe, runs at once
    (OUT / "vk_layer_settings.txt").write_text(
        "khronos_validation.enables = VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT\n"
        "khronos_validation.debug_action = VK_DBG_LAYER_ACTION_LOG_MSG\n"
        "khronos_validation.report_flags = error\n"
        "khronos_validation.log_filename = stdout\n")
    env = dict(os.environ, VK_LAYER_SETTINGS_PATH=str(OUT))
    failed = False
    for mode in ("offscreen", "objects", "swapchain", "engine", "engine-swapchain", "engine-compute",
                 "engine-tessellation", "engine-occlusion", "engine-rename", "engine-depth", "engine-loading",
                 "engine-targets"):
        command = {"engine": [engine], "engine-swapchain": [engine, "swapchain"],
                   "engine-compute": [engine, "compute"], "engine-tessellation": [engine, "tessellation"],
                   "engine-occlusion": [engine, "occlusion"], "engine-rename": [engine, "rename"],
                   "engine-depth": [engine, "depth"],
                   "engine-loading": [engine, "loading"], "engine-targets": [engine, "targets"]}.get(mode, [exe, mode])
        r = subprocess.run(command, capture_output=True, text=True, env=env)
        out = r.stdout + r.stderr
        print(out.rstrip())
        messages = [l for l in out.splitlines() if "VUID" in l or "SYNC-HAZARD" in l or "Validation Error" in l or "Validation Warning" in l]
        if r.returncode or messages:
            failed = True
            print(f"FAILED {mode}: exit {r.returncode}, {len(messages)} validation message(s)")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
