#!/usr/bin/env python3
"""Executable regression tests for the Win32-generated WASM GDI font atlas."""

from __future__ import annotations

import hashlib
import importlib.util
import json
import os
import struct
import tempfile
import unittest
from pathlib import Path
from unittest import mock


SCRIPT = Path(__file__).with_name("build_gdi_font_atlas.py")
SPEC = importlib.util.spec_from_file_location("build_gdi_font_atlas", SCRIPT)
assert SPEC and SPEC.loader
BUILDER = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(BUILDER)
REPO_ROOT = Path(__file__).resolve().parents[3]


@unittest.skipUnless(os.name == "nt", "the reference rasterizer is Win32 GDI")
class GdiFontAtlasTests(unittest.TestCase):
    def test_generator_compiles_self_tests_and_emits_certified_a4(self) -> None:
        # Antivirus scanners can transiently retain the freshly linked helper
        # executable on Windows after it exits.  That must not turn a passed
        # rasterization test into a cleanup failure.
        with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as temporary:
            atlas, manifest = BUILDER.build_gdi_font_atlas(
                REPO_ROOT,
                Path(temporary),
            )
            atlas_bytes = atlas.read_bytes()
            payload = json.loads(manifest.read_text(encoding="utf-8"))

            self.assertEqual(atlas_bytes[:8], b"OWGDA4\r\n")
            version, header_size = struct.unpack_from("<II", atlas_bytes, 8)
            self.assertEqual(version, 1)
            self.assertGreaterEqual(header_size, 128)
            self.assertTrue(payload["selfTest"]["passed"])
            self.assertEqual(payload["font"]["requestedFace"], "Tahoma")
            self.assertEqual(payload["font"]["realizedFace"].lower(), "tahoma")
            self.assertEqual(
                {
                    "height": payload["font"]["height"],
                    "weight": payload["font"]["weight"],
                    "charset": payload["font"]["charset"],
                    "outPrecision": payload["font"]["outPrecision"],
                    "clipPrecision": payload["font"]["clipPrecision"],
                    "quality": payload["font"]["quality"],
                    "pitchAndFamily": payload["font"]["pitchAndFamily"],
                },
                {
                    "height": 12,
                    "weight": 500,
                    "charset": 1,
                    "outPrecision": 4,
                    "clipPrecision": 0,
                    "quality": 4,
                    "pitchAndFamily": 2,
                },
            )
            self.assertEqual(payload["font"]["windowsAnsiCodePage"], 1252)
            self.assertEqual(payload["atlas"]["format"], "A4")
            self.assertEqual(payload["atlas"]["width"], 512)
            self.assertEqual(payload["atlas"]["height"], 256)
            self.assertEqual(payload["atlas"]["glyphCount"], 256)
            self.assertEqual(
                payload["atlas"]["sha256"],
                hashlib.sha256(atlas_bytes).hexdigest(),
            )
            self.assertEqual(len(payload["alphaHistogram"]), 16)
            self.assertEqual(
                sum(payload["alphaHistogram"]),
                payload["atlas"]["width"] * payload["atlas"]["height"],
            )
            self.assertEqual(
                payload["buildContract"]["schema"],
                "openwyd.gdi-font-atlas-build-contract",
            )
            self.assertEqual(len(payload["buildContract"]["digest"]), 64)
            BUILDER.validate_gdi_font_atlas_manifest(
                REPO_ROOT,
                manifest,
                atlas=atlas,
            )

            # Mutating a metric leaves the embedded pixel FNV unchanged.  The
            # certified manifest must still reject the binary before linking.
            mutated = bytearray(atlas_bytes)
            mutated[header_size] ^= 0x01
            atlas.write_bytes(mutated)
            with self.assertRaisesRegex(
                RuntimeError,
                "certified binary does not match",
            ):
                BUILDER.validate_gdi_font_atlas_manifest(
                    REPO_ROOT,
                    manifest,
                    atlas=atlas,
                )

    def test_concurrent_generator_edit_is_rejected_and_outputs_removed(
        self,
    ) -> None:
        with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as temporary:
            fake_repo = Path(temporary) / "repo"
            source = (
                fake_repo
                / "webclient/client-wasm/tools/generate_gdi_font_atlas.cpp"
            )
            source.parent.mkdir(parents=True)
            source.write_bytes(
                (
                    REPO_ROOT
                    / "webclient/client-wasm/tools/generate_gdi_font_atlas.cpp"
                ).read_bytes()
            )
            output = Path(temporary) / "output"

            def mutate_during_generation(**kwargs) -> None:
                source.write_text(
                    source.read_text(encoding="utf-8")
                    + "\n// concurrent contract mutation\n",
                    encoding="utf-8",
                )
                kwargs["atlas"].write_bytes(b"stale atlas")
                kwargs["manifest"].write_text(
                    '{"selfTest":{"passed":true}}\n',
                    encoding="utf-8",
                )

            with mock.patch.object(
                BUILDER,
                "_compile_and_run_generator",
                side_effect=mutate_during_generation,
            ):
                with self.assertRaisesRegex(
                    RuntimeError,
                    "changed while",
                ):
                    BUILDER.build_gdi_font_atlas(
                        fake_repo,
                        output,
                        REPO_ROOT.parent / ".tools",
                    )
            self.assertFalse((output / BUILDER.ATLAS_NAME).exists())
            self.assertFalse((output / BUILDER.MANIFEST_NAME).exists())


class GdiShimTests(unittest.TestCase):
    def test_wasm_shim_only_falls_back_for_a_nonmatching_font(self) -> None:
        shim = (
            REPO_ROOT
            / "webclient/client-wasm/compat/src/win32_emscripten_stubs.cpp"
        ).read_text(encoding="utf-8")
        linker = (
            REPO_ROOT
            / "webclient/client-wasm/tools/link_tmproject_wasm_startup.py"
        ).read_text(encoding="utf-8")
        self.assertIn('GdiAtlasFaceEquals(font->face_name, "Tahoma")', shim)
        self.assertIn("font->height == 12", shim)
        self.assertIn("font->weight == 500", shim)
        self.assertIn("font->quality == 4", shim)
        self.assertIn("font->pitch_and_family == 2", shim)
        self.assertIn("header.glyph_origin_x != 8", shim)
        self.assertIn("header.metrics_offset != sizeof(GdiFontAtlasHeader)", shim)
        self.assertIn("metric.advance < 0", shim)
        self.assertIn("metric.alpha_pixels > cell_pixels", shim)
        generator = (
            REPO_ROOT
            / "webclient/client-wasm/tools/generate_gdi_font_atlas.cpp"
        ).read_text(encoding="utf-8")
        self.assertIn("exhaustive display-byte pair", generator)
        self.assertIn("negative-kerning triple", generator)
        self.assertIn("GetKerningPairsA", generator)
        render_start = shim.index("int RenderTextToDIB")
        render_end = shim.index("// Measure text width", render_start)
        render = shim[render_start:render_end]
        self.assertLess(
            render.index("TryRenderGdiAtlas"),
            render.index("EnsureFontRenderer"),
        )
        self.assertLess(
            render.index("g_gdi_font_atlas_fallback_calls"),
            render.index("EnsureFontRenderer"),
        )
        self.assertIn("@/OpenWydGdiFontAtlas.bin", linker)
        self.assertIn("_wyd_gdi_font_atlas_last_alpha_histogram", linker)


if __name__ == "__main__":
    unittest.main(verbosity=2)
