"""Build the isolated, single-player TMSrv WebAssembly module."""

from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import os
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
os.chdir(ROOT)
src = Path("Servidor/Source/Code")
solo = Path("Servidor/Solo")
build = Path("webclient/client-wasm/build/solo")
build.mkdir(exist_ok=True, parents=True)
files = [
    *sorted((src / "TMSrv").glob("*.cpp")),
    src / "Basedef.cpp",
    src / "ConfigIni.cpp",
    *sorted(solo.glob("*.cpp")),
]
# Invalidate all objects on a toolchain, build flag or shared header change.
headers = [
    p
    for folder in (src, src.parent / "Compat", solo)
    for p in folder.rglob("*")
    if p.suffix in {".h", ".hpp", ".inl"}
]
newest_header = max(p.stat().st_mtime_ns for p in [Path(__file__), *headers])
version = subprocess.check_output(["em++", "--version"])
stamp = build / "toolchain.txt"
if not stamp.exists() or stamp.read_bytes() != version:
    for obj in build.glob("*.o"):
        obj.unlink()
    stamp.write_bytes(version)


def compile_source(p):
    obj = build / (p.stem + ".o")
    if obj.exists() and obj.stat().st_mtime_ns >= max(
        p.stat().st_mtime_ns, newest_header
    ):
        return obj
    cmd = [
        "em++",
        "-std=c++17",
        "-O1",
        "-fsigned-char",
        "-fexceptions",
        "-Wno-narrowing",
        "-w",
        "-DOPENWYD_HEADLESS=1",
        "-DOPENWYD_TMSRV=1",
        "-DOPENWYD_SOLO=1",
        "-D_CRT_SECURE_NO_WARNINGS=1",
        "-D_PACKET_DEBUG=1",
        "-IServidor/Source/Compat",
        "-I" + str(src),
        "-I" + str(src / "TMSrv"),
        "-c",
        str(p),
        "-o",
        str(obj),
    ]
    result = subprocess.run(cmd, stderr=subprocess.PIPE)
    if result.returncode:
        print(result.stderr.decode(errors="replace"), flush=True)
        return None
    return obj


with ThreadPoolExecutor(max_workers=int(os.getenv("SOLO_JOBS", "5"))) as pool:
    objects = list(pool.map(compile_source, files))
print(
    f"[solo] {len(files)} translation units, {objects.count(None)} failed", flush=True
)
if None in objects:
    sys.exit(1)
out = build / "tmsrv.mjs"
flags = [
    "-Wl,--error-limit=0",
    "-O1",
    "-fexceptions",
    "--no-entry",
    "-sMODULARIZE",
    "-sEXPORT_NAME=createTMSrv",
    "-sALLOW_MEMORY_GROWTH",
    "-sSTACK_SIZE=4194304",
    "-sEXPORTED_RUNTIME_METHODS=HEAPU8",
    "-sINITIAL_HEAP=48MB",
    "-sENVIRONMENT=web,node",
    "-sASSERTIONS=0",
]
data = Path("Servidor/Data")
# Explicit game-data allowlist. Never bundle accounts, logs or server addresses.
mount = []
for folder, names, target in [
    (
        "TMSrv",
        [
            "npc",
            "BaseSummon",
            "NPCGener.txt",
            "HeightMap.dat",
            "AttributeMap.dat",
            "Language.txt",
            "InitItem.csv",
            "Config/gameConfig.json",
            "Guard.txt",
            "QuestDiaria.txt",
        ],
        "/TMSRV/Run",
    ),
    (
        "Common",
        [
            "skilldata.csv",
            "ItemList.csv",
            "ItemEffect.h",
            "Itemname.csv",
            "Extraitem.bin",
        ],
        "/Common",
    ),
]:
    for name in names:
        mount += ["--preload-file", f"{data / folder / name}@{target}/{name}"]
subprocess.run(["em++", *objects, *flags, *mount, "-o", out], check=True)
