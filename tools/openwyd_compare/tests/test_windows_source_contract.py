from __future__ import annotations

import os
import subprocess
import unittest
from pathlib import Path


REPO_ROOT = Path(__file__).resolve().parents[3]
TOOLS_ROOT = REPO_ROOT / "tools"


class WindowsSourceContractTests(unittest.TestCase):
    @unittest.skipUnless(os.name == "nt", "requires Windows PowerShell")
    def test_contract_rejects_stale_dirty_inputs(self) -> None:
        completed = subprocess.run(
            [
                "powershell.exe",
                "-NoLogo",
                "-NoProfile",
                "-ExecutionPolicy",
                "Bypass",
                "-File",
                str(TOOLS_ROOT / "test_windows_source_contract.ps1"),
            ],
            cwd=REPO_ROOT,
            text=True,
            capture_output=True,
            timeout=120,
            check=False,
        )
        self.assertEqual(
            completed.returncode,
            0,
            msg=f"stdout:\n{completed.stdout}\nstderr:\n{completed.stderr}",
        )
        self.assertIn("PASS windows source contract", completed.stdout)

    def test_fast_build_is_incremental_and_contract_is_opt_in(self) -> None:
        build = (TOOLS_ROOT / "build_windows_source.ps1").read_text("utf-8")
        prepare = (
            TOOLS_ROOT / "prepare_windows_client_runtime.ps1"
        ).read_text("utf-8")

        target_selection = build.index(
            '$target = if ($Clean -or $VerifySourceContract) '
            '{ "Rebuild" } else { "Build" }'
        )
        target_argument = build.index('"/t:$target"')
        parallel_msbuild = build.index('"/m"')
        parallel_cpp = build.index('"/p:MultiProcessorCompilation=true"')
        multi_tool_task = build.index('"/p:UseMultiToolTask=true"')
        multi_proc_cl = build.index('"/p:MultiProcCL=true"')
        contract_guard = build.index("if ($VerifySourceContract) {")
        before = build.index(
            "$sourceContractBefore = New-OpenWydWindowsSourceContract"
        )
        tool_path = build.index("$toolPath = @(")
        escaped_tool_path = build.index(
            '$escapedToolPath = $toolPath.Replace("%", "%25").Replace(";", "%3B")'
        )
        executable_path = build.index('"/p:ExecutablePath=$escapedToolPath"')
        explicit_tool_paths = [
            build.index(f'"/p:{name}ToolPath=')
            for name in ("CL", "Link", "LIB", "RC", "Mt")
        ]
        arguments = build.index("$msbuildArguments = @(")
        invoke = build.index("& $msbuild @msbuildArguments")
        after = build.index(
            "$sourceContractAfter = New-OpenWydWindowsSourceContractFromManifest"
        )
        bind = build.index("$provenanceBindingSha256 = if ($VerifySourceContract)")
        bind_call = build.index(
            "Get-OpenWydWindowsProvenanceBindingSha256", bind
        )
        certified = build.index(
            "$metadata.sourceBuildCertified = $VerifySourceContract.IsPresent"
        )
        self.assertLess(target_selection, target_argument)
        self.assertLess(parallel_msbuild, before)
        self.assertLess(parallel_cpp, before)
        self.assertLess(multi_tool_task, before)
        self.assertLess(multi_proc_cl, before)
        self.assertLess(contract_guard, before)
        self.assertLess(target_argument, before)
        self.assertLess(tool_path, arguments)
        self.assertLess(tool_path, escaped_tool_path)
        self.assertLess(escaped_tool_path, arguments)
        self.assertLess(arguments, executable_path)
        self.assertLess(executable_path, before)
        for explicit_tool_path in explicit_tool_paths:
            self.assertLess(arguments, explicit_tool_path)
            self.assertLess(explicit_tool_path, before)
        self.assertLess(before, invoke)
        self.assertLess(invoke, after)
        self.assertLess(after, bind)
        self.assertLess(bind, bind_call)
        self.assertLess(bind_call, certified)
        self.assertLess(bind, certified)
        self.assertIn(
            "Normal development builds use MSBuild's incremental Build",
            build,
        )
        self.assertIn("This is intended for milestone verification", build)
        self.assertIn(
            "$sourceContractValidation = Assert-OpenWydWindowsSourceContract",
            prepare,
        )
        self.assertIn(
            "$provenanceBindingSha256 = "
            "Get-OpenWydWindowsProvenanceBindingSha256",
            prepare,
        )
        self.assertIn("if ($VerifySourceContract) {", prepare)
        self.assertIn('"structural-fast-path"', prepare)
        self.assertNotIn(
            "$existingHash = (Get-FileHash -LiteralPath $runtimeClient",
            prepare,
        )


if __name__ == "__main__":
    unittest.main()
