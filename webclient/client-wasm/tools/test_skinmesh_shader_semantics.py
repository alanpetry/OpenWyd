#!/usr/bin/env python3
"""Regression tests for the eight official WYD skin-mesh vertex shaders.

The production bridge CPU-replays these ``vs_1_1`` programs.  These tests keep
the replay contract tied to the shipped bytecode rather than to an inferred or
visually approximated shader.
"""

from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path
import re
import struct
import unittest


REPO_ROOT = Path(__file__).resolve().parents[3]
SHADER_DIR = REPO_ROOT / "v769ClientRelease" / "shader"
STUBS = (
    REPO_ROOT / "webclient/client-wasm/compat/src/win32_emscripten_stubs.cpp"
)
HASH_MATCHER = (
    REPO_ROOT / "webclient/client-wasm/tools/match_dx9_shader_hashes.py"
)

VS_1_1 = 0xFFFE0101
END = 0x0000FFFF
COMMENT = 0x0000FFFE
FNV1A64_OFFSET = 0xCBF29CE484222325
FNV1A64_PRIME = 0x100000001B3

# Operand counts after the opcode token for the subset used by skinmesh1..8.
OPERAND_COUNTS = {
    1: 2,   # mov
    2: 3,   # add
    4: 4,   # mad
    5: 3,   # mul
    7: 2,   # rsq
    8: 3,   # dp3
    10: 3,  # min
    11: 3,  # max
    16: 2,  # lit
    20: 3,  # m4x4
    21: 3,  # m4x3
    23: 3,  # m3x3
    31: 2,  # dcl: semantic token, destination
}

OPCODE_NAMES = {
    1: "mov",
    2: "add",
    4: "mad",
    5: "mul",
    7: "rsq",
    8: "dp3",
    10: "min",
    11: "max",
    16: "lit",
    20: "m4x4",
    21: "m4x3",
    23: "m3x3",
}

DCL_USAGE_NAMES = {
    0: "position",
    1: "blendweight",
    2: "blendindices",
    3: "normal",
    5: "texcoord",
}

REGISTER_TEMP = 0
REGISTER_INPUT = 1
REGISTER_CONST = 2
REGISTER_ADDR = 3
REGISTER_RASTOUT = 4
REGISTER_ATTROUT = 5
REGISTER_TEXCRDOUT = 6

EXPECTED_METADATA = {
    1: (0x1C5FBFA394385E90, 117),
    2: (0x851B469B88956E6A, 154),
    3: (0x7502E7DE3A0F9798, 175),
    4: (0xC73A19E04A083E83, 196),
    5: (0x64C1CFA12DEF9648, 116),
    6: (0xE5A5DFB6B216F392, 153),
    7: (0x2DD04E906789C060, 174),
    8: (0xECFD7D76250484CB, 195),
}

EXPECTED_SOURCE_PROFILES = {
    1: (1, "false", "true", 2, 1, "kRadialC95"),
    2: (2, "true", "true", 1, 2, "kLinearC6"),
    3: (3, "true", "true", 1, 2, "kLinearC6"),
    4: (4, "true", "true", 1, 2, "kLinearC6"),
    5: (1, "true", "false", 1, 2, "kLinearC6"),
    6: (2, "true", "false", 1, 2, "kLinearC6"),
    7: (3, "true", "false", 1, 2, "kLinearC6"),
    8: (4, "true", "false", 1, 2, "kLinearC6"),
}


@dataclass(frozen=True)
class Instruction:
    offset: int
    opcode: int
    operands: tuple[int, ...]


@dataclass(frozen=True)
class Shader:
    number: int
    dwords: tuple[int, ...]
    instructions: tuple[Instruction, ...]

    @property
    def assembly(self) -> tuple[str, ...]:
        return tuple(format_instruction(item) for item in self.instructions)


def fnv1a64(data: bytes) -> int:
    value = FNV1A64_OFFSET
    for byte in data:
        value ^= byte
        value = (value * FNV1A64_PRIME) & 0xFFFFFFFFFFFFFFFF
    return value


def read_shader(number: int) -> Shader:
    path = SHADER_DIR / f"skinmesh{number}.bin"
    blob = path.read_bytes()
    if len(blob) % 4:
        raise AssertionError(f"{path.name}: bytecode is not DWORD-aligned")

    all_dwords = struct.unpack(f"<{len(blob) // 4}I", blob)
    try:
        end_index = all_dwords.index(END)
    except ValueError as exc:
        raise AssertionError(f"{path.name}: END token is missing") from exc
    dwords = all_dwords[: end_index + 1]

    instructions: list[Instruction] = []
    cursor = 1
    while cursor < len(dwords):
        token = dwords[cursor]
        opcode = token & 0xFFFF
        if opcode == END:
            break
        if opcode == COMMENT:
            comment_size = (token >> 16) & 0x7FFF
            cursor += 1 + comment_size
            continue
        try:
            operand_count = OPERAND_COUNTS[opcode]
        except KeyError as exc:
            raise AssertionError(
                f"{path.name}: unsupported opcode {opcode} at DWORD {cursor}"
            ) from exc
        end = cursor + 1 + operand_count
        if end > len(dwords):
            raise AssertionError(
                f"{path.name}: truncated opcode {opcode} at DWORD {cursor}"
            )
        instructions.append(
            Instruction(cursor, opcode, tuple(dwords[cursor + 1 : end]))
        )
        cursor = end

    if cursor != len(dwords) - 1:
        raise AssertionError(
            f"{path.name}: parser stopped at DWORD {cursor}, "
            f"END is at {len(dwords) - 1}"
        )
    return Shader(number, tuple(dwords), tuple(instructions))


def register_type(token: int) -> int:
    return ((token >> 28) & 0x7) | ((token >> 8) & 0x18)


def register_name(token: int) -> str:
    number = token & 0x7FF
    kind = register_type(token)
    if kind == REGISTER_TEMP:
        return f"r{number}"
    if kind == REGISTER_INPUT:
        return f"v{number}"
    if kind == REGISTER_CONST:
        return f"c{number}"
    if kind == REGISTER_ADDR:
        return f"a{number}"
    if kind == REGISTER_RASTOUT:
        return {0: "oPos", 1: "oFog", 2: "oPts"}.get(
            number, f"oRast{number}"
        )
    if kind == REGISTER_ATTROUT:
        return f"oD{number}"
    if kind == REGISTER_TEXCRDOUT:
        return f"oT{number}"
    return f"reg{kind}[{number}]"


def format_destination(token: int) -> str:
    name = register_name(token)
    mask = (token >> 16) & 0xF
    if mask == 0xF:
        return name
    components = "".join(
        component
        for bit, component in enumerate("xyzw")
        if mask & (1 << bit)
    )
    return f"{name}.{components}"


def format_source(token: int) -> str:
    name = register_name(token)
    swizzle_bits = (token >> 16) & 0xFF
    swizzle = "".join(
        "xyzw"[(swizzle_bits >> (component * 2)) & 0x3]
        for component in range(4)
    )
    if swizzle != "xyzw":
        swizzle = swizzle[0] if len(set(swizzle)) == 1 else swizzle
        name = f"{name}.{swizzle}"
    if token & (1 << 13):
        name = f"{name}[a0.x]"

    modifier = (token >> 24) & 0xF
    if modifier == 1:
        return f"-{name}"
    if modifier != 0:
        return f"srcmod{modifier}({name})"
    return name


def format_instruction(instruction: Instruction) -> str:
    if instruction.opcode == 31:
        semantic = instruction.operands[0]
        usage = semantic & 0xF
        usage_index = (semantic >> 16) & 0xF
        usage_name = DCL_USAGE_NAMES.get(usage, f"usage{usage}")
        if usage_index:
            usage_name += str(usage_index)
        return (
            f"dcl_{usage_name} "
            f"{format_destination(instruction.operands[1])}"
        )

    name = OPCODE_NAMES[instruction.opcode]
    destination = format_destination(instruction.operands[0])
    sources = [format_source(token) for token in instruction.operands[1:]]
    return ", ".join((f"{name} {destination}", *sources))


def assert_contiguous(
    testcase: unittest.TestCase,
    assembly: tuple[str, ...],
    expected: tuple[str, ...],
) -> None:
    width = len(expected)
    for start in range(len(assembly) - width + 1):
        if assembly[start : start + width] == expected:
            return
    testcase.fail(
        "instruction sequence not found:\n  "
        + "\n  ".join(expected)
        + "\n\nactual:\n  "
        + "\n  ".join(assembly)
    )


class SkinMeshShaderSemanticsTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.shaders = {number: read_shader(number) for number in range(1, 9)}

    def test_official_bytecode_metadata_and_standard_fnv_hashes(self) -> None:
        observed_hashes: set[int] = set()
        for number, shader in self.shaders.items():
            with self.subTest(shader=number):
                expected_hash, expected_dwords = EXPECTED_METADATA[number]
                packed = struct.pack(
                    f"<{len(shader.dwords)}I", *shader.dwords
                )
                self.assertEqual(shader.dwords[0], VS_1_1)
                self.assertEqual(shader.dwords[-1], END)
                self.assertEqual(len(shader.dwords), expected_dwords)
                self.assertEqual(fnv1a64(packed), expected_hash)
                observed_hashes.add(expected_hash)
        self.assertEqual(len(observed_hashes), 8)

    def test_runtime_and_catalog_share_the_standard_fnv_offset(self) -> None:
        stubs = STUBS.read_text(encoding="utf-8")
        matcher = HASH_MATCHER.read_text(encoding="utf-8")
        self.assertIn(
            "constexpr uint64_t kOffset = 14695981039346656037ull;",
            stubs,
        )
        self.assertIn("h = 0xCBF29CE484222325", matcher)

    def test_shared_skin_output_uniform_has_matching_precision(self) -> None:
        stubs = STUBS.read_text(encoding="utf-8")
        declaration = "uniform mediump int uUseSkinShaderOutputs;"
        self.assertEqual(stubs.count(declaration), 2)
        self.assertNotIn(
            "\nuniform int uUseSkinShaderOutputs;",
            stubs,
        )

    def test_bridge_profile_table_matches_the_official_bytecode(self) -> None:
        stubs = STUBS.read_text(encoding="utf-8")
        for number, (expected_hash, expected_dwords) in (
            EXPECTED_METADATA.items()
        ):
            with self.subTest(shader=number):
                (
                    influences,
                    transform_c92,
                    uses_ndotl,
                    secondary_component,
                    stage1_component,
                    fog_formula,
                ) = EXPECTED_SOURCE_PROFILES[number]
                expected_row = (
                    rf"\{{\s*0x{expected_hash:016x}ull,\s*"
                    rf"{expected_dwords}u,\s*{influences}u,\s*"
                    rf"{transform_c92},\s*{uses_ndotl},\s*"
                    rf"{secondary_component}u,\s*{stage1_component}u,\s*"
                    rf"SkinMeshFogFormula::{fog_formula}\s*\}}"
                )
                self.assertRegex(stubs, re.compile(expected_row))
        self.assertIn(
            "profile.hash == shader->hash && "
            "profile.dword_count == shader->dword_count",
            stubs,
        )

    def test_declarations_and_influence_matrix_counts_match_profiles(
        self,
    ) -> None:
        base_declarations = (
            "dcl_position v0",
            "dcl_blendindices v2",
            "dcl_normal v3",
            "dcl_texcoord v4",
        )
        weighted_declarations = (
            "dcl_position v0",
            "dcl_blendweight v1",
            "dcl_blendindices v2",
            "dcl_normal v3",
            "dcl_texcoord v4",
        )
        for number, shader in self.shaders.items():
            with self.subTest(shader=number):
                influences = ((number - 1) % 4) + 1
                expected_declarations = (
                    base_declarations if number == 1 else weighted_declarations
                )
                self.assertEqual(
                    shader.assembly[: len(expected_declarations)],
                    expected_declarations,
                )
                self.assertEqual(
                    sum(item.opcode == 21 for item in shader.instructions),
                    influences,
                )
                expected_m3x3 = influences + (0 if number == 1 else 1)
                self.assertEqual(
                    sum(item.opcode == 23 for item in shader.instructions),
                    expected_m3x3,
                )

    def test_common_index_position_and_primary_texcoord_contract(self) -> None:
        for number, shader in self.shaders.items():
            with self.subTest(shader=number):
                assembly = shader.assembly
                self.assertIn("mul r1, v2.zyxw, c0.w", assembly)
                self.assertIn("m4x4 oPos, r4, c2", assembly)
                self.assertIn("mov oT0, v4", assembly)
                self.assertEqual(assembly[-1], "mov oT1, r4")

    def test_exact_blend_weight_and_bone_index_profiles(self) -> None:
        implicit_sum_swizzles = {
            2: "xzzz",
            3: "xxzz",
            4: "x",
            6: "xzzz",
            7: "xxzz",
            8: "x",
        }
        weighted_position_sources = {
            2: ("r0.w",),
            3: ("v1.y", "r0.w"),
            4: ("v1.y", "v1.z", "r0.w"),
            6: ("r0.w",),
            7: ("v1.y", "r0.w"),
            8: ("v1.y", "v1.z", "r0.w"),
        }
        for number, shader in self.shaders.items():
            with self.subTest(shader=number):
                assembly = shader.assembly
                influences = ((number - 1) % 4) + 1
                address_moves = tuple(
                    line for line in assembly if line.startswith("mov a0.x,")
                )
                self.assertEqual(
                    address_moves,
                    tuple(
                        f"mov a0.x, r1.{component}"
                        for component in "xyzw"[:influences]
                    ),
                )

                if influences == 1:
                    self.assertFalse(
                        any(line.startswith("dp3 r0.w, v1") for line in assembly)
                    )
                    self.assertFalse(
                        any(line.startswith("mad r4.xyz,") for line in assembly)
                    )
                    continue

                swizzle = implicit_sum_swizzles[number]
                assert_contiguous(
                    self,
                    assembly,
                    (
                        f"dp3 r0.w, v1.xyzz, c0.{swizzle}",
                        "add r0.w, -r0.w, c0.x",
                    ),
                )
                self.assertIn("mul r4.xyz, r4.xyzz, v1.x", assembly)
                position_mads = tuple(
                    line for line in assembly if line.startswith("mad r4.xyz,")
                )
                self.assertEqual(
                    position_mads,
                    tuple(
                        f"mad r4.xyz, r2.xyzz, {source}, r4"
                        for source in weighted_position_sources[number]
                    ),
                )

    def test_normal_space_and_diffuse_lighting_profiles(self) -> None:
        for number, shader in self.shaders.items():
            with self.subTest(shader=number):
                assembly = shader.assembly
                if number == 1:
                    self.assertNotIn("m3x3 r2.xyz, r5, c92", assembly)
                    self.assertIn("dp3 r1.x, r5, c1", assembly)
                else:
                    assert_contiguous(
                        self,
                        assembly,
                        (
                            "m3x3 r2.xyz, r5, c92",
                            "dp3 r2.w, r2, r2",
                            "rsq r2.w, r2.w",
                            "mul r2, r2, r2.w",
                            "dp3 r1.x, r2, c1",
                        ),
                    )

                if number <= 4:
                    assert_contiguous(
                        self,
                        assembly,
                        (
                            "mul r0, r1.y, c8",
                            "add r0, r0, c7",
                            "min oD0, r0, c0.x",
                        ),
                    )
                else:
                    assert_contiguous(
                        self,
                        assembly,
                        (
                            "mov r0, c7",
                            "add r0, r0, c8",
                            "min oD0, r0, c0.x",
                        ),
                    )

    def test_secondary_color_and_texcoord_profiles(self) -> None:
        for number, shader in self.shaders.items():
            with self.subTest(shader=number):
                offset_component = "y" if number == 1 else "z"
                secondary_component = "z" if number == 1 else "y"
                self.assertIn(
                    f"mov oD1, c0.{secondary_component}",
                    shader.assembly,
                )
                if number == 1:
                    expected_texcoords = (
                        "mov oT0, v4",
                        f"add r4.x, r5.x, c0.{offset_component}",
                        f"add r4.y, r4.y, c0.{offset_component}",
                        "mov oT1, r4",
                    )
                else:
                    expected_texcoords = (
                        f"add r4.x, r5.x, c0.{offset_component}",
                        f"add r4.y, r4.y, c0.{offset_component}",
                        "mov oT0, v4",
                        "mov oT1, r4",
                    )
                assert_contiguous(
                    self,
                    shader.assembly,
                    expected_texcoords,
                )

    def test_fog_profiles_preserve_c95_and_c6_formulas(self) -> None:
        shader1_fog = (
            "add r6, c6, -r4",
            "dp3 r6.w, r6.xyzz, r6.xyzz",
            "rsq r6.x, r6.w",
            "mul r6.x, r6.x, r6.w",
            "add r6.y, c95.y, -r6.x",
            "mul r6.z, r6.y, c95.z",
            "max r6.z, r6.z, c95.w",
            "min r6.z, r6.z, c0.x",
            "mov oFog, r6.z",
        )
        assert_contiguous(self, self.shaders[1].assembly, shader1_fog)

        linear_fog = (
            "add r0.x, -r4.z, c6.y",
            "mul r0.x, r0.x, c6.z",
            "max r0.x, r0.x, c6.w",
            "min oFog, r0.x, c6.x",
        )
        for number in range(2, 9):
            with self.subTest(shader=number):
                assert_contiguous(
                    self,
                    self.shaders[number].assembly,
                    linear_fog,
                )


if __name__ == "__main__":
    unittest.main(verbosity=2)
