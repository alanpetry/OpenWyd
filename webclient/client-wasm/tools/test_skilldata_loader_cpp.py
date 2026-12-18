#!/usr/bin/env python3
"""Compile and execute the production SkillData loader against malformed files."""

from __future__ import annotations

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

from build_gdi_font_atlas import discover_toolchain


TOOLS_DIRECTORY = Path(__file__).resolve().parent
REPO_ROOT = TOOLS_DIRECTORY.parents[2]
DEFAULT_TOOLS_ROOT = REPO_ROOT.parent / ".tools"
PROJECT_DIRECTORY = REPO_ROOT / "Projects" / "TMProject"
DIRECTX_INCLUDE = REPO_ROOT / "Dependencies" / "Directx" / "Include"
DIRECTX_LIBRARY = REPO_ROOT / "Dependencies" / "Directx" / "Lib"
BASEDEF_SOURCE = PROJECT_DIRECTORY / "Basedef.cpp"
HARNESS_SOURCE = TOOLS_DIRECTORY / "skilldata_loader_harness.cpp"
OFFICIAL_SKILL_DATA = REPO_ROOT / "v769ClientRelease" / "SkillData.bin"


def run_checked(command: list[str], *, cwd: Path, env: dict[str, str]) -> None:
    print(
        "[skilldata-loader-test]",
        subprocess.list2cmdline(command),
        flush=True,
    )
    subprocess.run(command, cwd=cwd, env=env, check=True)


def windows_include_arguments(toolchain: dict[str, Path]) -> list[str]:
    sdk_include = toolchain["sdk_include"]
    directories = (
        toolchain["msvc_include"],
        sdk_include / "ucrt",
        sdk_include / "shared",
        sdk_include / "um",
        sdk_include / "winrt",
        PROJECT_DIRECTORY,
        DIRECTX_INCLUDE,
    )
    return [
        argument
        for directory in directories
        for argument in ("/I", str(directory))
    ]


def windows_library_arguments(toolchain: dict[str, Path]) -> list[str]:
    sdk_library = toolchain["sdk_lib"]
    directories = (
        toolchain["msvc_lib"],
        sdk_library / "ucrt" / "x86",
        sdk_library / "um" / "x86",
        DIRECTX_LIBRARY,
    )
    return [f"/LIBPATH:{directory}" for directory in directories]


def run_windows_harness(tools_root: Path, build_directory: Path) -> None:
    toolchain = discover_toolchain(tools_root)
    executable = build_directory / "skilldata_loader_harness.exe"
    environment = os.environ.copy()
    environment["PATH"] = os.pathsep.join(
        (
            str(toolchain["compiler_bin"]),
            str(toolchain["sdk_bin"]),
            environment.get("PATH", ""),
        )
    )

    command = [
        str(toolchain["compiler"]),
        "/nologo",
        "/std:c++17",
        "/EHsc",
        "/O2",
        "/MT",
        "/Gy",
        "/Gw",
        "/D_CRT_SECURE_NO_WARNINGS",
        "/DWIN32",
        "/D_WINDOWS",
        *windows_include_arguments(toolchain),
        str(BASEDEF_SOURCE),
        str(HARNESS_SOURCE),
        f"/Fe:{executable}",
        "/link",
        "/OPT:REF",
        "/OPT:ICF",
        "/INCREMENTAL:NO",
        *windows_library_arguments(toolchain),
        "d3dx9.lib",
        "advapi32.lib",
        "wininet.lib",
        "user32.lib",
    ]
    run_checked(command, cwd=build_directory, env=environment)
    run_checked(
        [str(executable), str(OFFICIAL_SKILL_DATA)],
        cwd=build_directory,
        env=environment,
    )


def find_emscripten(tools_root: Path) -> Path | None:
    candidates = (
        tools_root / "emsdk" / "upstream" / "emscripten" / "em++.bat",
        tools_root / "emsdk" / "upstream" / "emscripten" / "em++.py",
    )
    return next((candidate for candidate in candidates if candidate.is_file()), None)


def emscripten_command_prefix(compiler: Path) -> list[str]:
    if compiler.suffix.lower() == ".py":
        python_root = compiler.parents[2] / "python"
        python_candidates = sorted(
            python_root.glob("*_64bit/python.exe"),
            reverse=True,
        )
        if python_candidates:
            return [str(python_candidates[0]), str(compiler)]
    return [str(compiler)]


def find_node(tools_root: Path) -> Path | None:
    system_node = shutil.which("node")
    if system_node:
        return Path(system_node)

    candidates = sorted(
        (
            *tools_root.glob("emsdk/node/*_64bit/bin/node.exe"),
            *tools_root.glob("node-*/node.exe"),
        ),
        reverse=True,
    )
    return candidates[0] if candidates else None


def run_wasm_harness(tools_root: Path, build_directory: Path) -> bool:
    compiler = find_emscripten(tools_root)
    node = find_node(tools_root)
    if compiler is None or node is None:
        print("[skilldata-loader-test] SKIP wasm: em++ or node is unavailable")
        return False

    output = build_directory / "skilldata_loader_harness.js"
    compatibility = REPO_ROOT / "webclient" / "client-wasm" / "compat" / "include"
    compiler_prefix = emscripten_command_prefix(compiler)
    command = [
        *compiler_prefix,
        "-std=c++17",
        "-O2",
        "-ffunction-sections",
        "-fdata-sections",
        "-fms-extensions",
        "-Wno-microsoft-cast",
        "-Wno-microsoft-anon-tag",
        "-Wno-unknown-pragmas",
        "-include",
        str(compatibility / "tm_emscripten_prelude.h"),
        f"-I{compatibility / 'case_shims'}",
        f"-I{compatibility}",
        f"-I{PROJECT_DIRECTORY}",
        f"-I{DIRECTX_INCLUDE}",
        "-DWIN32",
        "-D_WINDOWS",
        "-D_CRT_SECURE_NO_WARNINGS",
        str(BASEDEF_SOURCE),
        str(HARNESS_SOURCE),
        "-Wl,--gc-sections",
        "-sENVIRONMENT=node",
        "-sEXIT_RUNTIME=1",
        f"--preload-file={OFFICIAL_SKILL_DATA}@/official-SkillData.bin",
        "-o",
        str(output),
    ]
    environment = os.environ.copy()
    environment["EMSDK"] = str(tools_root / "emsdk")
    if len(compiler_prefix) == 2:
        python = Path(compiler_prefix[0])
        environment["EMSDK_PYTHON"] = str(python)
        environment["PATH"] = os.pathsep.join(
            (
                str(python.parent),
                str(node.parent),
                environment.get("PATH", ""),
            )
        )
    run_checked(command, cwd=build_directory, env=environment)
    run_checked(
        [str(node), str(output), "/official-SkillData.bin"],
        cwd=build_directory,
        env=environment,
    )
    return True


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tools-root", type=Path, default=DEFAULT_TOOLS_ROOT)
    parser.add_argument("--windows-only", action="store_true")
    parser.add_argument("--wasm-only", action="store_true")
    arguments = parser.parse_args()
    if arguments.windows_only and arguments.wasm_only:
        parser.error("--windows-only and --wasm-only are mutually exclusive")

    for required in (BASEDEF_SOURCE, HARNESS_SOURCE, OFFICIAL_SKILL_DATA):
        if not required.is_file():
            raise RuntimeError(f"required input is missing: {required}")

    with tempfile.TemporaryDirectory(
        prefix="openwyd-skilldata-loader-",
        ignore_cleanup_errors=True,
    ) as temporary:
        build_directory = Path(temporary)
        if not arguments.wasm_only:
            run_windows_harness(arguments.tools_root.resolve(), build_directory)
        if not arguments.windows_only:
            wasm_ran = run_wasm_harness(
                arguments.tools_root.resolve(),
                build_directory,
            )
            if arguments.wasm_only and not wasm_ran:
                raise RuntimeError(
                    "--wasm-only requested, but em++ or node is unavailable"
                )

    print("[skilldata-loader-test] PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
