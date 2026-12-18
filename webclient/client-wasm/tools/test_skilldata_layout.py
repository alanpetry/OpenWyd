#!/usr/bin/env python3
"""Regression tests for the official 104-byte SkillData.bin records."""

from __future__ import annotations

import hashlib
from pathlib import Path
import re
import struct
import unittest


REPO_ROOT = Path(__file__).resolve().parents[3]
SKILL_DATA = REPO_ROOT / "v769ClientRelease" / "SkillData.bin"
BASEDEF_HEADER = REPO_ROOT / "Projects" / "TMProject" / "Basedef.h"
BASEDEF_SOURCE = REPO_ROOT / "Projects" / "TMProject" / "Basedef.cpp"
FIELD_SOURCE = REPO_ROOT / "Projects" / "TMProject" / "TMFieldScene.cpp"

RECORD_COUNT = 248
RECORD_SIZE = 104
PAYLOAD_SIZE = RECORD_COUNT * RECORD_SIZE
FILE_SIZE = PAYLOAD_SIZE + 4
OFFICIAL_CHECKSUM = 1_721_795
OFFICIAL_SHA256 = (
    "9a294f0c1194bb3d0342f7f6146acbaafe50c07f6c7d5ab053f095936ff74d5c"
)

PREFIX_FIELDS = (
    "SkillPoint",
    "TargetType",
    "ManaSpent",
    "Delay",
    "Range",
    "InstanceType",
    "InstanceValue",
    "TickType",
    "TickValue",
    "AffectType",
    "AffectValue",
    "AffectTime",
)
SUFFIX_FIELDS = (
    "InstanceAttribute",
    "TickAttribute",
    "Aggressive",
    "MaxTarget",
    "bParty",
    "AffectResist",
    "Passive",
    "ForceDamage",
    "SkillId",
    "StartOnCooldown",
)

SENTINELS = {
    0: (
        (24, 3, 15, 4, 2, 4, 10, 0, 0, 0, 0, 0),
        (10, 0, 0, 10, 0, 0, 0, 0),
        (10, 0, 0, 10, 0, 0, 0, 0),
        (4, 0, 1, 13, 0, 3, 0, 1, 1, 0),
    ),
    1: (
        (48, 4, 20, 3, 0, 0, 0, 0, 0, 1, 2, 3),
        (10, 0, 0, 10, 0, 0, 0, 0),
        (10, 0, 0, 10, 0, 0, 0, 0),
        (2, 0, 1, 13, 0, 2, 0, 0, 2, 0),
    ),
    23: (
        (227, 3, 150, 4, 4, 3, 210, 0, 0, 1, 2, 3),
        (8, 0, 0, 7, 0, 0, 0, 0),
        (8, 0, 0, 7, 0, 0, 0, 0),
        (2, 0, 1, 8, 0, 2, 0, 1, 24, 0),
    ),
    24: (
        (12, 1, 5, 2, 6, 4, 15, 0, 0, 0, 0, 0),
        (7, 0, 0, 7, 0, 0, 0, 0),
        (5, 0, 0, 7, 0, 0, 0, 0),
        (4, 0, 1, 1, 0, 3, 0, 1, 25, 0),
    ),
    95: (
        (227, 0, 60, 30, 0, 0, 0, 0, 0, 28, 1, 12),
        (19, 0, 0, 8, 0, 0, 0, 0),
        (10, 0, 0, 8, 0, 0, 0, 0),
        (0, 0, 0, 1, 0, 0, 0, 0, 96, 0),
    ),
    102: (
        (0, 0, 75, 1200, 0, 0, 0, 0, 0, 29, 0, 1),
        (24, 0, 0, 24, 0, 0, 0, 0),
        (24, 0, 0, 24, 0, 0, 0, 0),
        (0, 0, 0, 1, 0, 0, 0, 0, 103, 0),
    ),
}


def official_checksum(payload: bytes) -> int:
    total = 0
    for index, byte in enumerate(payload):
        value = byte if byte < 128 else byte - 256
        mod = index % 9
        if mod == 0:
            total += 2 * value
        if mod == 1:
            total += value ^ 0xFF
        if mod == 2:
            total += int(value / 3)
        if mod == 3:
            total += 2 * value
        if mod == 4:
            total -= value ^ 0x5A
        if mod == 5:
            total -= value
        else:
            total += int(value / 5)
    return total


def decode_record(payload: bytes, index: int) -> dict[str, int | tuple[int, ...]]:
    start = index * RECORD_SIZE
    encrypted = payload[start : start + RECORD_SIZE]
    decoded = bytes(value ^ 0x5A for value in encrypted)
    prefix = struct.unpack_from("<12i", decoded)
    suffix = struct.unpack_from("<10i", decoded, 64)
    record: dict[str, int | tuple[int, ...]] = dict(zip(PREFIX_FIELDS, prefix))
    record["Act1"] = tuple(decoded[48:56])
    record["Act2"] = tuple(decoded[56:64])
    record.update(zip(SUFFIX_FIELDS, suffix))
    return record


def valid_skill_data_blob(blob: bytes) -> bool:
    return (
        len(blob) == FILE_SIZE
        and official_checksum(blob[:PAYLOAD_SIZE]) == OFFICIAL_CHECKSUM
    )


class SkillDataLayoutTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.blob = SKILL_DATA.read_bytes()
        cls.payload = cls.blob[:PAYLOAD_SIZE]

    def test_official_asset_identity_size_and_checksum(self) -> None:
        self.assertEqual(len(self.blob), FILE_SIZE)
        self.assertEqual(
            hashlib.sha256(self.blob).hexdigest(),
            OFFICIAL_SHA256,
        )
        self.assertEqual(official_checksum(self.payload), OFFICIAL_CHECKSUM)

    def test_all_active_records_keep_their_embedded_one_based_index(self) -> None:
        for index in (*range(0, 104), *range(200, 248)):
            with self.subTest(index=index):
                self.assertEqual(
                    decode_record(self.payload, index)["SkillId"],
                    index + 1,
                )
        for index in range(104, 200):
            with self.subTest(index=index):
                self.assertEqual(
                    decode_record(self.payload, index)["SkillId"],
                    0,
                )

    def test_decoded_sentinel_records_use_the_official_stride(self) -> None:
        for index, expected in SENTINELS.items():
            record = decode_record(self.payload, index)
            observed = (
                tuple(record[field] for field in PREFIX_FIELDS),
                record["Act1"],
                record["Act2"],
                tuple(record[field] for field in SUFFIX_FIELDS),
            )
            with self.subTest(index=index):
                self.assertEqual(observed, expected)

    def test_loader_contract_rejects_payload_damage_and_wrong_size(self) -> None:
        damaged = bytearray(self.blob)
        damaged[0] ^= 0x01
        self.assertFalse(valid_skill_data_blob(bytes(damaged)))
        self.assertFalse(valid_skill_data_blob(self.blob[:-1]))
        self.assertFalse(valid_skill_data_blob(self.blob + b"\x00"))

    def test_random_trailer_is_required_but_not_treated_as_checksum(self) -> None:
        changed_trailer = self.blob[:PAYLOAD_SIZE] + b"\xDE\xAD\xBE\xEF"
        self.assertTrue(valid_skill_data_blob(changed_trailer))

    def test_only_official_initial_cooldown_skills_are_marked(self) -> None:
        marked = [
            index
            for index in range(RECORD_COUNT)
            if decode_record(self.payload, index)["StartOnCooldown"]
        ]
        self.assertEqual(marked, [200, 213, 224])

    def test_client_struct_and_loader_preserve_the_binary_contract(self) -> None:
        header = BASEDEF_HEADER.read_text(encoding="utf-8")
        source = BASEDEF_SOURCE.read_text(encoding="utf-8")
        field = FIELD_SOURCE.read_text(encoding="utf-8")

        struct_match = re.search(
            r"struct STRUCT_SPELL\s*\{(?P<body>.*?)\};",
            header,
            re.DOTALL,
        )
        self.assertIsNotNone(struct_match)
        body = struct_match.group("body")
        self.assertLess(body.index("int ForceDamage;"), body.index("int SkillId;"))
        self.assertLess(body.index("int SkillId;"), body.index("int StartOnCooldown;"))
        self.assertIn("Empirical: the official asset stores the one-based record index", body)
        self.assertIn("static_assert(sizeof(STRUCT_SPELL) == 104", header)
        for field_name, offset in (
            ("Act1", 48),
            ("Act2", 56),
            ("InstanceAttribute", 64),
            ("ForceDamage", 92),
            ("SkillId", 96),
            ("StartOnCooldown", 100),
        ):
            with self.subTest(field=field_name):
                self.assertIn(
                    f"static_assert(offsetof(STRUCT_SPELL, {field_name}) == {offset}",
                    header,
                )
        self.assertIn("constexpr int kOfficialSkillDataChecksum = 1721795;", source)
        self.assertIn("const size_t size = sizeof(g_pSpell);", source)
        self.assertIn("BASE_GetSum2(temp, static_cast<int>(size))", source)
        self.assertIn("static_cast<signed char>(p[i])", source)
        self.assertIn("if (g_pSpell[i].StartOnCooldown)", field)
        self.assertIn("m_dwSkillLastTime[i] = dwServerTime;", field)


if __name__ == "__main__":
    unittest.main(verbosity=2)
