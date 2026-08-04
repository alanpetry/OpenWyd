#!/usr/bin/env python3
"""Build identity-checked tangent normal/roughness maps for Optimized actors."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import struct
import tempfile
from pathlib import Path

import numpy as np
from PIL import Image, ImageFilter

from audit_visual_quality import decode_texture


MAGIC = b"OWNRv1\0\0"
HEADER_SIZE = 40


def fnv1a64(data: bytes) -> int:
    value = 0xCBF29CE484222325
    for byte in data:
        value = ((value ^ byte) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return value


def atomic_write(path: Path, data: bytes) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    descriptor, name = tempfile.mkstemp(prefix=f".{path.name}.", dir=path.parent)
    temporary = Path(name)
    try:
        with os.fdopen(descriptor, "wb") as stream:
            stream.write(data)
        os.replace(temporary, path)
    finally:
        temporary.unlink(missing_ok=True)


def material_map(image: Image.Image, strength: float) -> Image.Image:
    rgb_image = image.convert("RGB")
    rgb = np.asarray(rgb_image, dtype=np.float32) / 255.0
    linear = np.where(rgb <= 0.04045, rgb / 12.92, ((rgb + 0.055) / 1.055) ** 2.4)
    height = linear @ np.asarray((0.2126, 0.7152, 0.0722), dtype=np.float32)
    height = np.asarray(
        Image.fromarray(np.clip(height * 255.0, 0, 255).astype(np.uint8), "L")
        .filter(ImageFilter.GaussianBlur(radius=0.55)),
        dtype=np.float32,
    ) / 255.0
    padded = np.pad(height, 1, mode="edge")
    gx = (
        padded[:-2, 2:] + 2.0 * padded[1:-1, 2:] + padded[2:, 2:]
        - padded[:-2, :-2] - 2.0 * padded[1:-1, :-2] - padded[2:, :-2]
    ) * 0.25
    gy = (
        padded[2:, :-2] + 2.0 * padded[2:, 1:-1] + padded[2:, 2:]
        - padded[:-2, :-2] - 2.0 * padded[:-2, 1:-1] - padded[:-2, 2:]
    ) * 0.25
    normal = np.stack((-gx * strength, gy * strength, np.ones_like(gx)), axis=2)
    normal /= np.maximum(np.linalg.norm(normal, axis=2, keepdims=True), 1.0e-6)
    saturation = np.max(rgb, axis=2) - np.min(rgb, axis=2)
    detail = np.clip((np.abs(gx) + np.abs(gy)) * 3.0, 0.0, 1.0)
    roughness = np.clip(0.62 - saturation * 0.22 - height * 0.10 + detail * 0.18, 0.24, 0.88)
    packed = np.empty((*height.shape, 4), dtype=np.uint8)
    packed[:, :, :3] = np.clip(np.rint((normal * 0.5 + 0.5) * 255.0), 0, 255).astype(np.uint8)
    packed[:, :, 3] = np.clip(np.rint(roughness * 255.0), 0, 255).astype(np.uint8)
    return Image.fromarray(packed, "RGBA")


def resize_material_map(image: Image.Image, size: tuple[int, int]) -> Image.Image:
    resized = np.asarray(image.resize(size, Image.Resampling.LANCZOS), dtype=np.float32)
    normal = resized[:, :, :3] / 255.0 * 2.0 - 1.0
    normal /= np.maximum(np.linalg.norm(normal, axis=2, keepdims=True), 1.0e-6)
    packed = resized.astype(np.uint8)
    packed[:, :, :3] = np.clip(np.rint((normal * 0.5 + 0.5) * 255.0), 0, 255).astype(np.uint8)
    return Image.fromarray(packed, "RGBA")


def mip_chain(image: Image.Image) -> list[Image.Image]:
    levels = [image]
    while levels[-1].width > 1 or levels[-1].height > 1:
        levels.append(resize_material_map(
            levels[-1],
            (max(1, levels[-1].width // 2), max(1, levels[-1].height // 2)),
        ))
    return levels


def encode(source: bytes, source_size: tuple[int, int], levels: list[Image.Image]) -> bytes:
    payload = bytearray(struct.pack(
        "<8sIIQIIII", MAGIC, 1, HEADER_SIZE, fnv1a64(source),
        source_size[0], source_size[1], len(levels), 0,
    ))
    for level in levels:
        rgba = level.tobytes()
        payload.extend(struct.pack("<III", level.width, level.height, len(rgba)))
        payload.extend(rgba)
    return bytes(payload)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--repo-root", type=Path, default=Path("."))
    parser.add_argument("--manifest", type=Path, default=Path(
        "webclient/client-wasm/config/optimized-material-assets.json"))
    parser.add_argument("--entry", action="append", default=[])
    parser.add_argument("--include-unapproved", action="store_true")
    args = parser.parse_args()
    root = args.repo_root.resolve()
    manifest = json.loads((root / args.manifest).read_text(encoding="utf-8"))
    if manifest.get("schemaVersion") != 1:
        raise ValueError("unsupported material map manifest")
    selected = {value.replace("\\", "/").lower() for value in args.entry}
    entries = [entry for entry in manifest["entries"] if
               (entry.get("approved") is True or args.include_unapproved) and
               (not selected or entry["source"].replace("\\", "/").lower() in selected)]
    if not entries:
        raise ValueError("manifest has no matching material maps")
    output_root = root / "webclient/client-wasm/assets/optimized-materials"
    generated = []
    for entry in entries:
        relative = Path(entry["source"])
        source_path = root / "v769ClientRelease" / relative
        source = source_path.read_bytes()
        original = decode_texture(source_path)
        levels = mip_chain(material_map(original, float(entry.get("normalStrength", 2.0))))
        destination = output_root / Path(f"{relative.as_posix()}.ownr")
        atomic_write(destination, encode(source, original.size, levels))
        generated.append({
            "source": relative.as_posix(),
            "sourceFnv1a64": f"{fnv1a64(source):016x}",
            "sourceSha256": hashlib.sha256(source).hexdigest(),
            "sourceSize": list(original.size),
            "output": destination.relative_to(root).as_posix(),
            "outputSha256": hashlib.sha256(destination.read_bytes()).hexdigest(),
            "normalStrength": float(entry.get("normalStrength", 2.0)),
            "mipCount": len(levels),
        })
        print(f"[optimized-material] {relative.as_posix()} {original.width}x{original.height} mips={len(levels)}")
    generated.sort(key=lambda value: value["source"].lower())
    atomic_write(output_root / "generated-manifest.json",
                 (json.dumps({"schemaVersion": 1, "format": "OWNRv1", "generated": generated},
                             indent=2, sort_keys=True) + "\n").encode("utf-8"))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
