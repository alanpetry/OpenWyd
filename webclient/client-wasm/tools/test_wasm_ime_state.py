#!/usr/bin/env python3
"""Static contract tests for the stateful WASM IMM compatibility layer."""

from __future__ import annotations

import unittest
from pathlib import Path


REPO_ROOT = Path(__file__).resolve().parents[3]
STUBS = (
    REPO_ROOT / "webclient/client-wasm/compat/src/win32_emscripten_stubs.cpp"
).read_text(encoding="utf-8")


def function_body(name: str) -> str:
    marker = f"{name}("
    start = STUBS.index(marker)
    brace = STUBS.index("{", start)
    depth = 0
    for index in range(brace, len(STUBS)):
        if STUBS[index] == "{":
            depth += 1
        elif STUBS[index] == "}":
            depth -= 1
            if depth == 0:
                return STUBS[brace + 1 : index]
    raise AssertionError(f"unterminated function: {name}")


class WasmImeStateTests(unittest.TestCase):
    def test_conversion_and_sentence_state_round_trip(self) -> None:
        setter = function_body("ImmSetConversionStatus")
        getter = function_body("ImmGetConversionStatus")
        self.assertIn("state->conversion = fdwConversion;", setter)
        self.assertIn("state->sentence = fdwSentence;", setter)
        self.assertIn("*lpfdwConversion = state->conversion;", getter)
        self.assertIn("*lpfdwSentence = state->sentence;", getter)

    def test_open_state_round_trip(self) -> None:
        setter = function_body("ImmSetOpenStatus")
        getter = function_body("ImmGetOpenStatus")
        self.assertIn("state->open = fOpen ? TRUE : FALSE;", setter)
        self.assertIn("return state ? state->open : FALSE;", getter)

    def test_window_association_restores_the_previous_context(self) -> None:
        associate = function_body("ImmAssociateContext")
        get_context = function_body("ImmGetContext")
        self.assertIn("g_window_ime_contexts[hWnd] = hIMC;", associate)
        self.assertIn("return previous;", associate)
        self.assertIn("g_window_ime_contexts.find(hWnd)", get_context)
        self.assertIn("DefaultImeContext()", get_context)

    def test_destroyed_context_cannot_retain_mutable_state(self) -> None:
        destroy = function_body("ImmDestroyContext")
        self.assertIn("g_ime_contexts.erase(hIMC)", destroy)
        self.assertIn("window.second = nullptr;", destroy)


if __name__ == "__main__":
    unittest.main(verbosity=2)
