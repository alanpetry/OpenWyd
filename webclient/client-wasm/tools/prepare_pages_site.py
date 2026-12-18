#!/usr/bin/env python3
"""Package the complete TMProject WASM build for GitHub Pages."""

from __future__ import annotations

import argparse
import hashlib
import json
import shutil
from pathlib import Path

STATIC_RUNTIME_FILES = (
    "startup_harness.html",
    "tmproject_startup.js",
    "openwyd_assets.js",
)


def _publish_entrypoints(out_dir: Path, startup_state: Path, asset_state: Path,
                         field_preview: bool) -> None:
    """Pin each entry point to one build, including the optional TMSrv module."""
    harness = out_dir / "startup_harness.html"
    html = harness.read_text(encoding="utf-8")
    # The mutable development bootstraps can be cached independently by Pages.
    html = html.replace("./openwyd_assets.js", "./" + _read_runtime_name(asset_state, "loader"))
    html = html.replace("./tmproject_startup.js", "./" + _read_runtime_name(startup_state, "javascript"))
    if field_preview:
        digest = hashlib.sha256(html.encode())
        for name in ("solo.mjs", "tmsrv.mjs", "tmsrv.wasm", "tmsrv.data"):
            with (out_dir / name).open("rb") as f:
                for block in iter(lambda: f.read(1024 * 1024), b""):
                    digest.update(block)
        html = html.replace("./solo.mjs", "./solo.mjs?v=" + digest.hexdigest()[:20])
    harness.write_text(html, encoding="utf-8")
    entry = "solo" if field_preview else "demo"
    index = html.replace("<html ", f'<html data-entry="{entry}" ', 1)
    (out_dir / "index.html").write_text(index, encoding="utf-8")


def _read_runtime_name(state_path: Path, key: str) -> str:
    state = json.loads(state_path.read_text(encoding="utf-8"))
    name = state.get(key)
    if not isinstance(name, str) or not name or Path(name).name != name:
        raise SystemExit(f"{state_path.name} has invalid {key!r}")
    return name


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--link-dir", type=Path, default=Path("webclient/client-wasm/build/link"))
    parser.add_argument("--out-dir", type=Path, default=Path("webclient/client-wasm/build/pages"))
    parser.add_argument("--max-bytes", type=int, default=900 * 1024 * 1024)
    parser.add_argument(
        "--field-preview", action="store_true",
        help="Serve Field directly without the WebSocket login used by Docker.",
    )
    args = parser.parse_args()

    link_dir = args.link_dir.resolve()
    out_dir = args.out_dir.resolve()
    startup_state = link_dir / "tmproject_startup.state.json"
    asset_state = link_dir / "openwyd_assets.state.json"
    runtime_files = {
        *STATIC_RUNTIME_FILES,
        _read_runtime_name(startup_state, "javascript"),
        _read_runtime_name(startup_state, "wasm"),
        _read_runtime_name(asset_state, "loader"),
        _read_runtime_name(asset_state, "data"),
    }
    missing = [
        name for name in sorted(runtime_files)
        if not (link_dir / name).is_file() or (link_dir / name).stat().st_size == 0
    ]
    if missing:
        raise SystemExit(f"missing linked runtime files: {', '.join(missing)}")

    if out_dir.exists():
        shutil.rmtree(out_dir)
    out_dir.mkdir(parents=True)

    for name in sorted(runtime_files):
        destination = out_dir / name
        shutil.copyfile(link_dir / name, destination)
        destination.chmod(0o644)
        for suffix in (".gz", ".br"):
            compressed = link_dir / f"{name}{suffix}"
            if compressed.is_file():
                compressed_destination = out_dir / compressed.name
                shutil.copyfile(compressed, compressed_destination)
                compressed_destination.chmod(0o644)
    logo = Path(__file__).resolve().parents[1] / "assets/openwyd.svg"
    shutil.copyfile(logo, out_dir / logo.name)
    if args.field_preview:
        for name in ("tmsrv.mjs", "tmsrv.wasm", "tmsrv.data"):
            shutil.copyfile(link_dir.parent / "solo" / name, out_dir / name)
        root = Path(__file__).resolve().parents[3]
        shutil.copyfile(root / "Servidor/Solo/solo.mjs", out_dir / "solo.mjs")
        music = root / "v769ClientRelease/music"
        (out_dir / "music").mkdir()
        for track in music.glob("*.mp3"):
            shutil.copyfile(track, out_dir / "music" / track.name)
    _publish_entrypoints(out_dir, startup_state, asset_state, args.field_preview)
    (out_dir / ".nojekyll").write_text("", encoding="utf-8")

    size = sum(path.stat().st_size for path in out_dir.rglob("*") if path.is_file())
    if size > args.max_bytes:
        raise SystemExit(f"Pages payload is {size} bytes, above the {args.max_bytes} byte safety limit")

    print(f"[pages] payload={size} bytes output={out_dir}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
