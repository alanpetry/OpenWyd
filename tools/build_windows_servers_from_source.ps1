<#
.SYNOPSIS
Builds the recovered DBSrv and TMSrv sources without trusting recovered binaries.

.DESCRIPTION
Copies a text-only subset of an external server source bundle into an ignored
artifact directory, applies the debug-only OPENWYD_COMPARE loopback adaptation
to that copy, compiles the .cpp entries from the two vcxproj files, and prepares
a loopback runtime from data files only.

Recovered EXEs, DLLs, LIBs, objects, PDBs, and other compiled files are never
copied into the working source or runtime and are never passed to the linker.
The linker receives only the MSVC/Windows SDK libraries listed in this script.

The accepted input layouts are:

  <ServerSourceRoot>\Source\Code\DBSrv\DBSrv.vcxproj
  <ServerSourceRoot>\Source\Code\TMSrv\TMSrv.vcxproj
  <ServerSourceRoot>\Server\DBSrv\run
  <ServerSourceRoot>\Server\TMSrv\run

or a direct Source root, with -RuntimeDataRoot pointing at the Server data root.

.PARAMETER ServerSourceRoot
External bundle root or direct Source root. The default is the ignored
artifacts/server-stack/input directory.

.PARAMETER RuntimeDataRoot
Server data root containing Common, DBSrv/run, and TMSrv/run. It is inferred
from a bundle layout when omitted.

.PARAMETER StateSnapshotRoot
Optional stable snapshot containing exactly account, char, and capsule
directories. The builder stages and hashes this input before compilation,
imports it instead of the runtime data's flat-file state, validates both test
accounts through CFileDB::DBReadAccount, and records source/runtime hashes.
Capture this directory only after DBSrv and TMSrv have stopped.

.PARAMETER SynchronizeTestAccounts
With StateSnapshotRoot, clone the first test account's complete gameplay state
to the second through the official CFileDB read/write implementation while
preserving only AccountName and Char[].MobName as transport identities. This is
an explicit test-fixture operation; without this switch unequal state fails.

.PARAMETER PrepareFieldFixture
With StateSnapshotRoot and SynchronizeTestAccounts, prepare all four official
class slots for deterministic Field coverage through CFileDB::DBReadAccount and
CFileDB::DBWriteAccount. The fixture preserves account/character identities and
official class equipment, enables the 24 normal class skills, installs a stable
20-slot skill bar, and supplies deterministic level, stats, coin, and a small
item set for real gameplay paths.

.PARAMETER OutputRoot
Ignored output directory. It must be a strict descendant of this repository's
artifacts directory. The default is artifacts/server-stack/source-build.

.PARAMETER Project
Build both servers (default) or one server while still preparing the data-only
runtime.

.PARAMETER Clean
Starts a fresh build/runtime generation after moving the previous generated
trees to a timestamped backup. Without this switch a sentinel-owned successful
output is reused incrementally and its live server state is preserved.

.PARAMETER ValidateOnly
Validates paths and the expected source/data layout without copying or building.

.PARAMETER RestoreBaseline
Restores account, char, and capsule from the generated baseline snapshot. The
servers must be stopped. Current state is moved to a timestamped backup first.

.PARAMETER TestAccountOne
First local comparison account. It is created through CFileDB::AddAccount.

.PARAMETER TestAccountTwo
Second local comparison account. It is created through CFileDB::AddAccount.

.PARAMETER TestAccountPassword
Password used only for the two local comparison accounts. It is written only
to an ignored local manifest. Do not pass a real credential.

.PARAMETER Help
Prints command-line help without probing the source bundle or toolchain.
#>
[CmdletBinding()]
param(
    [string]$ServerSourceRoot = "",

    [string]$RuntimeDataRoot = "",

    [string]$StateSnapshotRoot = "",

    [switch]$SynchronizeTestAccounts,

    [switch]$PrepareFieldFixture,

    [string]$OutputRoot = "",

    [string]$RepoRoot = "",

    [string]$ToolsRoot = "",

    [ValidateSet("All", "DBSrv", "TMSrv")]
    [string]$Project = "All",

    [switch]$Clean,

    [switch]$ValidateOnly,

    [switch]$RestoreBaseline,

    [string]$TestAccountOne = "CMPNATIVE",

    [string]$TestAccountTwo = "CMPWASM",

    [string]$TestAccountPassword = "compare123",

    [Alias("h")]
    [switch]$Help
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

if ($Help) {
    @"
Usage:
  powershell -ExecutionPolicy Bypass -File tools/build_windows_servers_from_source.ps1 [options]

Options:
  -ServerSourceRoot <path>  Bundle root or direct Source root.
  -RuntimeDataRoot <path>   Server data root when it cannot be inferred.
  -StateSnapshotRoot <path> Stable account/char/capsule snapshot to import.
  -SynchronizeTestAccounts  Clone master gameplay state to shadow via CFileDB.
  -PrepareFieldFixture      Prepare four skill-ready class slots through CFileDB.
  -OutputRoot <path>        Strict descendant of artifacts/.
  -RepoRoot <path>          Override the detected OpenWyd repository root.
  -ToolsRoot <path>         Override the workspace-local .tools directory.
  -Project All|DBSrv|TMSrv  Select projects (default: All).
  -Clean                    Fresh rebuild after backing up generated trees.
  -ValidateOnly             Validate paths/layout only.
  -RestoreBaseline          Restore flat-file state; servers must be stopped.
  -TestAccountOne <id>      First local test account (default: CMPNATIVE).
  -TestAccountTwo <id>      Second local test account (default: CMPWASM).
  -TestAccountPassword <p>  Local-only test password (default: compare123).
  -Help                     Print this message.

Default input layout:
  artifacts/server-stack/input/Source
  artifacts/server-stack/input/Server

Default output:
  artifacts/server-stack/source-build
"@
    return
}

function Get-FullPath {
    param(
        [Parameter(Mandatory = $true)]
        [string]$Path,

        [string]$BasePath = (Get-Location).Path
    )

    if ([IO.Path]::IsPathRooted($Path)) {
        return [IO.Path]::GetFullPath($Path)
    }

    return [IO.Path]::GetFullPath((Join-Path $BasePath $Path))
}

function Add-TrailingSeparator {
    param(
        [Parameter(Mandatory = $true)]
        [string]$Path
    )

    return $Path.TrimEnd([char[]]@('\', '/')) + [IO.Path]::DirectorySeparatorChar
}

function Test-PathWithin {
    param(
        [Parameter(Mandatory = $true)]
        [string]$Candidate,

        [Parameter(Mandatory = $true)]
        [string]$Parent
    )

    $candidatePath = (Get-FullPath $Candidate).TrimEnd([char[]]@('\', '/'))
    $parentPath = (Get-FullPath $Parent).TrimEnd([char[]]@('\', '/'))
    if ($candidatePath.Equals($parentPath, [StringComparison]::OrdinalIgnoreCase)) {
        return $true
    }

    $prefix = $parentPath + [IO.Path]::DirectorySeparatorChar
    return $candidatePath.StartsWith($prefix, [StringComparison]::OrdinalIgnoreCase)
}

function Get-RelativePath {
    param(
        [Parameter(Mandatory = $true)]
        [string]$BasePath,

        [Parameter(Mandatory = $true)]
        [string]$Path
    )

    $baseUri = New-Object Uri((Add-TrailingSeparator (Get-FullPath $BasePath)))
    $pathUri = New-Object Uri((Get-FullPath $Path))
    $relative = [Uri]::UnescapeDataString($baseUri.MakeRelativeUri($pathUri).ToString())
    return $relative.Replace('/', '\')
}

function Assert-Directory {
    param(
        [Parameter(Mandatory = $true)]
        [string]$Path,

        [Parameter(Mandatory = $true)]
        [string]$Description
    )

    if (-not (Test-Path -LiteralPath $Path -PathType Container)) {
        throw "$Description not found: $Path"
    }
}

function Assert-File {
    param(
        [Parameter(Mandatory = $true)]
        [string]$Path,

        [Parameter(Mandatory = $true)]
        [string]$Description
    )

    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        throw "$Description not found: $Path"
    }
}

function Assert-NotFileSystemRoot {
    param(
        [Parameter(Mandatory = $true)]
        [string]$Path,

        [Parameter(Mandatory = $true)]
        [string]$Description
    )

    $fullPath = (Get-FullPath $Path).TrimEnd([char[]]@('\', '/'))
    $root = [IO.Path]::GetPathRoot($fullPath).TrimEnd([char[]]@('\', '/'))
    if ($fullPath.Equals($root, [StringComparison]::OrdinalIgnoreCase)) {
        throw "Refusing dangerous $Description at a filesystem root: $Path"
    }
}

function Assert-NoReparsePoints {
    param(
        [Parameter(Mandatory = $true)]
        [string]$Root,

        [Parameter(Mandatory = $true)]
        [string]$Description
    )

    $reparsePoints = @(
        Get-ChildItem -LiteralPath $Root -Force -Recurse -ErrorAction Stop |
            Where-Object { ($_.Attributes -band [IO.FileAttributes]::ReparsePoint) -ne 0 }
    )
    if ($reparsePoints.Count -ne 0) {
        throw "$Description contains a reparse point, which is not accepted: $($reparsePoints[0].FullName)"
    }
}

function Get-LatestVersionDirectory {
    param(
        [Parameter(Mandatory = $true)]
        [string]$Parent,

        [Parameter(Mandatory = $true)]
        [scriptblock]$Predicate
    )

    $candidates = @(
        Get-ChildItem -LiteralPath $Parent -Directory -ErrorAction Stop |
            Where-Object $Predicate |
            Sort-Object { [version]$_.Name } -Descending
    )
    if ($candidates.Count -eq 0) {
        throw "No compatible version directory found below $Parent"
    }

    return $candidates[0]
}

function Get-PeMachine {
    param(
        [Parameter(Mandatory = $true)]
        [string]$Path
    )

    $stream = [IO.File]::Open(
        $Path,
        [IO.FileMode]::Open,
        [IO.FileAccess]::Read,
        [IO.FileShare]::ReadWrite
    )
    $reader = New-Object IO.BinaryReader($stream)
    try {
        if ($reader.ReadUInt16() -ne 0x5A4D) {
            throw "Output is not an MZ executable: $Path"
        }
        $stream.Position = 0x3C
        $peOffset = $reader.ReadInt32()
        $stream.Position = $peOffset
        if ($reader.ReadUInt32() -ne 0x00004550) {
            throw "Output does not contain a PE signature: $Path"
        }
        return $reader.ReadUInt16()
    }
    finally {
        $reader.Dispose()
        $stream.Dispose()
    }
}

function Test-IsPortableExecutable {
    param(
        [Parameter(Mandatory = $true)]
        [string]$Path
    )

    $file = Get-Item -LiteralPath $Path
    if ($file.Length -lt 2) {
        return $false
    }

    $stream = [IO.File]::Open(
        $Path,
        [IO.FileMode]::Open,
        [IO.FileAccess]::Read,
        [IO.FileShare]::ReadWrite
    )
    try {
        return ($stream.ReadByte() -eq 0x4D -and $stream.ReadByte() -eq 0x5A)
    }
    finally {
        $stream.Dispose()
    }
}

function Write-JsonFile {
    param(
        [Parameter(Mandatory = $true)]
        [string]$Path,

        [Parameter(Mandatory = $true)]
        [object]$Value,

        [int]$Depth = 12
    )

    $json = $Value | ConvertTo-Json -Depth $Depth
    [IO.File]::WriteAllText(
        $Path,
        $json + [Environment]::NewLine,
        (New-Object Text.UTF8Encoding($false))
    )
}

function Write-TextFileIfChanged {
    param(
        [Parameter(Mandatory = $true)]
        [string]$Path,

        [Parameter(Mandatory = $true)]
        [string]$Text,

        [Parameter(Mandatory = $true)]
        [Text.Encoding]$Encoding
    )

    if (
        (Test-Path -LiteralPath $Path -PathType Leaf) -and
        [IO.File]::ReadAllText($Path, $Encoding).Equals(
            $Text,
            [StringComparison]::Ordinal
        )
    ) {
        return $false
    }
    [IO.File]::WriteAllText($Path, $Text, $Encoding)
    return $true
}

function Copy-TreeFiles {
    param(
        [Parameter(Mandatory = $true)]
        [string]$Source,

        [Parameter(Mandatory = $true)]
        [string]$Destination,

        [Parameter(Mandatory = $true)]
        [scriptblock]$IncludeFile,

        [hashtable]$PreviousFiles = @{}
    )

    New-Item -ItemType Directory -Force -Path $Destination | Out-Null
    foreach ($directory in @(Get-ChildItem -LiteralPath $Source -Directory -Recurse -Force)) {
        $relativeDirectory = Get-RelativePath $Source $directory.FullName
        New-Item -ItemType Directory -Force -Path (Join-Path $Destination $relativeDirectory) | Out-Null
    }

    $copied = New-Object Collections.Generic.List[object]
    $excluded = New-Object Collections.Generic.List[object]
    foreach ($file in @(Get-ChildItem -LiteralPath $Source -File -Recurse -Force | Sort-Object FullName)) {
        $relative = Get-RelativePath $Source $file.FullName
        $decision = & $IncludeFile $file $relative
        if ($decision.Include) {
            $destinationFile = Join-Path $Destination $relative
            New-Item -ItemType Directory -Force -Path (Split-Path -Parent $destinationFile) | Out-Null
            $previousKey = $relative.ToLowerInvariant()
            $reused = $false
            if (
                $PreviousFiles.ContainsKey($previousKey) -and
                (Test-Path -LiteralPath $destinationFile -PathType Leaf)
            ) {
                $previous = $PreviousFiles[$previousKey]
                if (
                    $previous.PSObject.Properties.Name -contains
                        "sourceLastWriteUtcTicks"
                ) {
                    $reused = (
                        [long]$previous.size -eq [long]$file.Length -and
                        [long]$previous.sourceLastWriteUtcTicks -eq
                            [long]$file.LastWriteTimeUtc.Ticks
                    )
                }
            }
            if (-not $reused) {
                Copy-Item -LiteralPath $file.FullName -Destination $destinationFile -Force
            }
            $copied.Add([ordered]@{
                path = $relative
                size = $file.Length
                sha256 = (Get-FileHash -Algorithm SHA256 -LiteralPath $file.FullName).Hash
                sourceLastWriteUtcTicks = [long]$file.LastWriteTimeUtc.Ticks
                copyAction = if ($reused) { "reused" } else { "copied" }
            })
        }
        else {
            $entry = [ordered]@{
                path = $relative
                size = $file.Length
                reason = $decision.Reason
            }
            if ($decision.Hash) {
                $entry.sha256 = (Get-FileHash -Algorithm SHA256 -LiteralPath $file.FullName).Hash
            }
            $excluded.Add($entry)
        }
    }

    return [ordered]@{
        copied = $copied.ToArray()
        excluded = $excluded.ToArray()
    }
}

function Add-CompareAnchoredPatch {
    param(
        [Parameter(Mandatory = $true)]
        [string]$Path,

        [Parameter(Mandatory = $true)]
        [string]$RelativePath,

        [Parameter(Mandatory = $true)]
        [string]$Description,

        [Parameter(Mandatory = $true)]
        [string]$Anchor,

        [Parameter(Mandatory = $true)]
        [string]$Replacement,

        [Parameter(Mandatory = $true)]
        [string]$Marker,

        [Parameter(Mandatory = $true)]
        [Text.Encoding]$Encoding
    )

    Assert-File $Path $RelativePath
    $beforeHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $Path).Hash
    $text = [IO.File]::ReadAllText($Path, $Encoding)
    if ($text.IndexOf($Marker, [StringComparison]::Ordinal) -ge 0) {
        return [ordered]@{
            file = $RelativePath
            patch = $Description
            result = "already-present"
            guard = "defined(OPENWYD_COMPARE) && defined(_DEBUG)"
            beforeSha256 = $beforeHash
            afterSha256 = $beforeHash
        }
    }

    $first = $text.IndexOf($Anchor, [StringComparison]::Ordinal)
    if ($first -lt 0 -or
        $text.IndexOf($Anchor, $first + $Anchor.Length, [StringComparison]::Ordinal) -ge 0) {
        throw "$Description anchor is missing or ambiguous: $Path"
    }

    $text = $text.Substring(0, $first) + $Replacement + $text.Substring($first + $Anchor.Length)
    [IO.File]::WriteAllText($Path, $text, $Encoding)
    return [ordered]@{
        file = $RelativePath
        patch = $Description
        result = "applied"
        guard = "defined(OPENWYD_COMPARE) && defined(_DEBUG)"
        beforeSha256 = $beforeHash
        afterSha256 = (Get-FileHash -Algorithm SHA256 -LiteralPath $Path).Hash
    }
}

function Apply-CompareSourcePatches {
    param(
        [Parameter(Mandatory = $true)]
        [string]$WorkCodeRoot,

        [Parameter(Mandatory = $true)]
        [string]$RepoRoot
    )

    $windows1252 = [Text.Encoding]::GetEncoding(1252)
    $patchResults = New-Object Collections.Generic.List[object]

    $serverPath = Join-Path $WorkCodeRoot "DBSrv\Server.cpp"
    Assert-File $serverPath "DBSrv Server.cpp"
    $serverText = [IO.File]::ReadAllText($serverPath, $windows1252)
    $newLine = if ($serverText.Contains("`r`n")) { "`r`n" } else { "`n" }
    $loopbackMarker = "// OPENWYD_COMPARE deterministic loopback server identity"
    if ($serverText.IndexOf($loopbackMarker, [StringComparison]::Ordinal) -lt 0) {
        $anchor = "`t/*freeaddrinfo(res);"
        $anchorIndex = $serverText.IndexOf($anchor, [StringComparison]::Ordinal)
        if ($anchorIndex -lt 0 -or
            $serverText.IndexOf($anchor, $anchorIndex + $anchor.Length, [StringComparison]::Ordinal) -ge 0) {
            throw "DBSrv loopback patch anchor is missing or ambiguous: $serverPath"
        }

        $blockLines = @(
            "#if defined(OPENWYD_COMPARE) && defined(_DEBUG)",
            $loopbackMarker,
            "`tif (ServerIndex == -1)",
            "`t{",
            "`t`tfor (i = 0; i < MAX_SERVERGROUP; i++)",
            "`t`t{",
            "`t`t`tif (!strcmp(g_pServerList[i][0], `"127.0.0.1`"))",
            "`t`t`t{",
            "`t`t`t`tServerIndex = i;",
            "`t`t`t`tLocalIP[0] = 127;",
            "`t`t`t`tLocalIP[1] = 0;",
            "`t`t`t`tLocalIP[2] = 0;",
            "`t`t`t`tLocalIP[3] = 1;",
            "`t`t`t`tbreak;",
            "`t`t`t}",
            "`t`t}",
            "`t}",
            "#endif",
            ""
        )
        $block = ($blockLines -join $newLine) + $newLine
        $serverText = $serverText.Insert($anchorIndex, $block)
        [IO.File]::WriteAllText($serverPath, $serverText, $windows1252)
        $patchResults.Add([ordered]@{
            file = "DBSrv\Server.cpp"
            patch = "debug-only loopback server identity"
            result = "applied"
            guard = "defined(OPENWYD_COMPARE) && defined(_DEBUG)"
        })
    }
    else {
        $patchResults.Add([ordered]@{
            file = "DBSrv\Server.cpp"
            patch = "debug-only loopback server identity"
            result = "already-present"
            guard = "defined(OPENWYD_COMPARE) && defined(_DEBUG)"
        })
    }

    $cFileDbPath = Join-Path $WorkCodeRoot "DBSrv\CFileDB.cpp"
    Assert-File $cFileDbPath "DBSrv CFileDB.cpp"
    $cFileDbBeforeHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $cFileDbPath).Hash
    $cFileDbText = [IO.File]::ReadAllText($cFileDbPath, $windows1252)
    $characterInitMarker = "OPENWYD_COMPARE deterministic character-login packet"
    $characterInitMarkerCount = [Text.RegularExpressions.Regex]::Matches(
        $cFileDbText,
        [Text.RegularExpressions.Regex]::Escape($characterInitMarker)
    ).Count
    if ($characterInitMarkerCount -eq 0) {
        $characterDeclarationPattern =
            "(?m)^([ `t]*)MSG_CNFCharacterLogin sm;\r?`n"
        $characterDeclarations = [Text.RegularExpressions.Regex]::Matches(
            $cFileDbText,
            $characterDeclarationPattern
        )
        if ($characterDeclarations.Count -ne 2) {
            throw "Expected exactly two DBSrv MSG_CNFCharacterLogin declarations, found $($characterDeclarations.Count): $cFileDbPath"
        }
        $cFileDbText = [Text.RegularExpressions.Regex]::Replace(
            $cFileDbText,
            $characterDeclarationPattern,
            {
                param($match)
                $indent = $match.Groups[1].Value
                return (
                    "${indent}MSG_CNFCharacterLogin sm;`r`n" +
                    "#if defined(OPENWYD_COMPARE) && defined(_DEBUG)`r`n" +
                    "${indent}// $characterInitMarker`r`n" +
                    "${indent}memset(&sm, 0, sizeof(sm));`r`n" +
                    "#endif`r`n"
                )
            }
        )
        [IO.File]::WriteAllText($cFileDbPath, $cFileDbText, $windows1252)
        $characterInitResult = "applied"
    }
    elseif ($characterInitMarkerCount -eq 2) {
        $characterInitResult = "already-present"
    }
    else {
        throw "DBSrv character-login initialization marker count is invalid: $characterInitMarkerCount"
    }
    $patchResults.Add([ordered]@{
        file = "DBSrv\CFileDB.cpp"
        patch = "zero both character-login response structs before assigning official fields"
        result = $characterInitResult
        guard = "defined(OPENWYD_COMPARE) && defined(_DEBUG)"
        occurrences = 2
        beforeSha256 = $cFileDbBeforeHash
        afterSha256 = (Get-FileHash -Algorithm SHA256 -LiteralPath $cFileDbPath).Hash
    })

    foreach ($rankingHeaderRelative in @("Basedef.h", "TMSrv\Basedef.h")) {
        $rankingHeaderPath = Join-Path $WorkCodeRoot $rankingHeaderRelative
        Assert-File $rankingHeaderPath "ranking Basedef header"
        $rankingHeaderBeforeHash =
            (Get-FileHash -Algorithm SHA256 -LiteralPath $rankingHeaderPath).Hash
        $rankingHeaderText =
            [IO.File]::ReadAllText($rankingHeaderPath, $windows1252)
        $rankingInitMarker =
            "OPENWYD_COMPARE deterministic empty ranking name"
        if ($rankingHeaderText.IndexOf(
                $rankingInitMarker,
                [StringComparison]::Ordinal) -lt 0) {
            $rankingInitPattern =
                "(?s)(STRUCT_RANKING\(\)[ `t\r\n]*\{[ `t\r\n]*)(Name\[0\][ `t]*=[ `t]*'\\0';)"
            $rankingInitMatches = [Text.RegularExpressions.Regex]::Matches(
                $rankingHeaderText,
                $rankingInitPattern
            )
            if ($rankingInitMatches.Count -ne 1) {
                throw "Expected exactly one STRUCT_RANKING default constructor in ${rankingHeaderRelative}, found $($rankingInitMatches.Count)"
            }
            $rankingHeaderText =
                [Text.RegularExpressions.Regex]::Replace(
                    $rankingHeaderText,
                    $rankingInitPattern,
                    {
                        param($match)
                        return (
                            $match.Groups[1].Value +
                            "#if defined(OPENWYD_COMPARE) && defined(_DEBUG)`r`n" +
                            "`t`t// $rankingInitMarker`r`n" +
                            "`t`tmemset(Name, 0, sizeof(Name));`r`n" +
                            "#else`r`n" +
                            "`t`t" + $match.Groups[2].Value + "`r`n" +
                            "#endif"
                        )
                    }
                )
            [IO.File]::WriteAllText(
                $rankingHeaderPath,
                $rankingHeaderText,
                $windows1252)
            $rankingInitResult = "applied"
        }
        else {
            $rankingInitResult = "already-present"
        }
        $patchResults.Add([ordered]@{
            file = $rankingHeaderRelative
            patch = "zero unused bytes in empty ranking names for deterministic DB packets"
            result = $rankingInitResult
            guard = "defined(OPENWYD_COMPARE) && defined(_DEBUG)"
            beforeSha256 = $rankingHeaderBeforeHash
            afterSha256 =
                (Get-FileHash -Algorithm SHA256 -LiteralPath $rankingHeaderPath).Hash
        })
    }

    $sqliteHeader = Join-Path $WorkCodeRoot "DBSrv\Sqlite_Connect.h"
    Assert-File $sqliteHeader "DBSrv Sqlite_Connect.h"
    $sqliteText = [IO.File]::ReadAllText($sqliteHeader, $windows1252)
    $sqlitePattern = "(?m)^[ `t]*#include[ `t]+<sqlite3\.h>[ `t]*\r?\n"
    $sqliteMatches = [Text.RegularExpressions.Regex]::Matches($sqliteText, $sqlitePattern)
    if ($sqliteMatches.Count -gt 1) {
        throw "Unexpected duplicate sqlite3 includes: $sqliteHeader"
    }
    if ($sqliteMatches.Count -eq 1) {
        $sqliteText = [Text.RegularExpressions.Regex]::Replace($sqliteText, $sqlitePattern, "")
        [IO.File]::WriteAllText($sqliteHeader, $sqliteText, $windows1252)
        $sqliteResult = "applied"
    }
    else {
        $sqliteResult = "already-absent"
    }
    $patchResults.Add([ordered]@{
        file = "DBSrv\Sqlite_Connect.h"
        patch = "remove unused missing sqlite3 header"
        result = $sqliteResult
        evidence = "Sqlite_Connect.cpp contains no active sqlite3 call"
    })

    $overlayRoot = Join-Path $RepoRoot "tools\openwyd_compare\server_compare"
    Assert-Directory $overlayRoot "tracked server compare overlay"
    foreach ($overlayEntry in @(
        [ordered]@{
            sourceName = "OpenWydCompareServer.h"
            destination = "TMSrv\OpenWydCompareServer.h"
        },
        [ordered]@{
            sourceName = "OpenWydCompareServer.cpp"
            destination = "TMSrv\OpenWydCompareServer.cpp"
        },
        [ordered]@{
            sourceName = "OpenWydCompareDbServer.h"
            destination = "DBSrv\OpenWydCompareDbServer.h"
        },
        [ordered]@{
            sourceName = "OpenWydCompareDbServer.cpp"
            destination = "DBSrv\OpenWydCompareDbServer.cpp"
        }
    )) {
        $overlaySource = Join-Path $overlayRoot $overlayEntry.sourceName
        $overlayDestination = Join-Path $WorkCodeRoot $overlayEntry.destination
        Assert-File $overlaySource "tracked server compare overlay source"
        if (Test-IsPortableExecutable $overlaySource) {
            throw "Server compare overlay source is unexpectedly a PE payload: $overlaySource"
        }
        $overlayText = [IO.File]::ReadAllText($overlaySource, (New-Object Text.UTF8Encoding($false)))
        $encodedOverlayText = $windows1252.GetString(
            $windows1252.GetBytes($overlayText)
        )
        $overlayChanged = (
            -not (Test-Path -LiteralPath $overlayDestination -PathType Leaf) -or
            -not [IO.File]::ReadAllText(
                $overlayDestination,
                $windows1252
            ).Equals($encodedOverlayText, [StringComparison]::Ordinal)
        )
        if ($overlayChanged) {
            [IO.File]::WriteAllText(
                $overlayDestination,
                $encodedOverlayText,
                $windows1252
            )
        }
        $patchResults.Add([ordered]@{
            file = $overlayEntry.destination
            patch = "copy tracked deterministic shadow-session overlay"
            result = if ($overlayChanged) { "copied" } else { "unchanged" }
            guard = "defined(OPENWYD_COMPARE) && defined(_DEBUG)"
            template = Get-RelativePath $RepoRoot $overlaySource
            templateSha256 = (Get-FileHash -Algorithm SHA256 -LiteralPath $overlaySource).Hash
            outputSha256 = (Get-FileHash -Algorithm SHA256 -LiteralPath $overlayDestination).Hash
        })
    }

    $dbCompareIncludeAnchor = "#include `"Sqlite_Connect.h`""
    $dbCompareIncludeBlock = @(
        "#include `"Sqlite_Connect.h`"",
        "#include `"OpenWydCompareDbServer.h`""
    ) -join $newLine
    $patchResults.Add((Add-CompareAnchoredPatch `
        -Path $serverPath `
        -RelativePath "DBSrv\Server.cpp" `
        -Description "include DBSrv transport RNG isolation lifecycle" `
        -Anchor $dbCompareIncludeAnchor `
        -Replacement $dbCompareIncludeBlock `
        -Marker "#include `"OpenWydCompareDbServer.h`"" `
        -Encoding $windows1252))

    $dbCompareInitAnchor = "Log(`"start log`", `"-system`", 0);"
    $dbCompareInitBlock = @(
        "Log(`"start log`", `"-system`", 0);",
        "#if defined(OPENWYD_COMPARE) && defined(_DEBUG)",
        "`tOpenWydCompareDbServerEnsureInitialized();",
        "#endif"
    ) -join $newLine
    $patchResults.Add((Add-CompareAnchoredPatch `
        -Path $serverPath `
        -RelativePath "DBSrv\Server.cpp" `
        -Description "install DBSrv keyword hook after the official log starts" `
        -Anchor $dbCompareInitAnchor `
        -Replacement $dbCompareInitBlock `
        -Marker "OpenWydCompareDbServerEnsureInitialized();" `
        -Encoding $windows1252))

    $dbCompareRequestAnchor = "cFileDB.ProcessMessage(msg, conn);"
    $dbCompareRequestBlock = @(
        "#if defined(OPENWYD_COMPARE) && defined(_DEBUG)",
        "`t{",
        "`t`tOpenWydCompareDbServerRequestScope compareDbRequestScope(conn, msg);",
        "`t`tif (!compareDbRequestScope.IsValid())",
        "`t`t`treturn;",
        "`t`t$dbCompareRequestAnchor",
        "`t}",
        "#else",
        "`t$dbCompareRequestAnchor",
        "#endif"
    ) -join $newLine
    $patchResults.Add((Add-CompareAnchoredPatch `
        -Path $serverPath `
        -RelativePath "DBSrv\Server.cpp" `
        -Description "scope every synchronous configured DB request and all of its responses" `
        -Anchor $dbCompareRequestAnchor `
        -Replacement $dbCompareRequestBlock `
        -Marker "OpenWydCompareDbServerRequestScope compareDbRequestScope" `
        -Encoding $windows1252))

    $cpsockHeader = Join-Path $WorkCodeRoot "CPSock.h"
    $cpsockHeaderAnchor = "class  CPSock"
    $cpsockHeaderBlock = @(
        "#if defined(OPENWYD_COMPARE) && defined(_DEBUG)",
        "class CPSock;",
        "typedef BOOL (*CPSOCK_COMPARE_BEFORE_ADD_MESSAGE)(CPSock*, char*, int);",
        "typedef BOOL (*CPSOCK_COMPARE_AFTER_ADD_MESSAGE)(CPSock*, int, int);",
        "typedef BOOL (*CPSOCK_COMPARE_SEND_MESSAGE)(CPSock*);",
        "typedef BOOL (*CPSOCK_COMPARE_CHOOSE_KEYWORD)(CPSock*, char*, int, unsigned char*, BOOL*);",
        "void CPSock_SetCompareHooks(",
        "    CPSOCK_COMPARE_BEFORE_ADD_MESSAGE beforeHook,",
        "    CPSOCK_COMPARE_AFTER_ADD_MESSAGE afterHook,",
        "    CPSOCK_COMPARE_SEND_MESSAGE sendHook,",
        "    CPSOCK_COMPARE_CHOOSE_KEYWORD keywordHook);",
        "#endif",
        "",
        "class  CPSock"
    ) -join $newLine
    $patchResults.Add((Add-CompareAnchoredPatch `
        -Path $cpsockHeader `
        -RelativePath "CPSock.h" `
        -Description "declare pre/post encryption compare hooks" `
        -Anchor $cpsockHeaderAnchor `
        -Replacement $cpsockHeaderBlock `
        -Marker "CPSOCK_COMPARE_BEFORE_ADD_MESSAGE" `
        -Encoding $windows1252))

    $cpsockRawSendAnchor = "`tBOOL`tSendMessageA`t`t();"
    $cpsockRawSendBlock = @(
        "`tBOOL`tSendMessageA`t`t();",
        "#if defined(OPENWYD_COMPARE) && defined(_DEBUG)",
        "`tBOOL`tSendMessageARaw`t`t(int maxBytes, int* bytesSent, int* socketError);",
        "#endif"
    ) -join $newLine
    $patchResults.Add((Add-CompareAnchoredPatch `
        -Path $cpsockHeader `
        -RelativePath "CPSock.h" `
        -Description "expose an unhooked send primitive for non-recursive paired flush" `
        -Anchor $cpsockRawSendAnchor `
        -Replacement $cpsockRawSendBlock `
        -Marker "SendMessageARaw" `
        -Encoding $windows1252))

    $cpsockSource = Join-Path $WorkCodeRoot "CPSock.cpp"
    $cpsockGlobalAnchor = "int ConnectPort = 0;"
    $cpsockGlobalBlock = @(
        "int ConnectPort = 0;",
        "",
        "#if defined(OPENWYD_COMPARE) && defined(_DEBUG)",
        "static CPSOCK_COMPARE_BEFORE_ADD_MESSAGE g_compareBeforeAddMessage = NULL;",
        "static CPSOCK_COMPARE_AFTER_ADD_MESSAGE g_compareAfterAddMessage = NULL;",
        "static CPSOCK_COMPARE_SEND_MESSAGE g_compareSendMessage = NULL;",
        "static CPSOCK_COMPARE_CHOOSE_KEYWORD g_compareChooseKeyword = NULL;",
        "",
        "void CPSock_SetCompareHooks(",
        "    CPSOCK_COMPARE_BEFORE_ADD_MESSAGE beforeHook,",
        "    CPSOCK_COMPARE_AFTER_ADD_MESSAGE afterHook,",
        "    CPSOCK_COMPARE_SEND_MESSAGE sendHook,",
        "    CPSOCK_COMPARE_CHOOSE_KEYWORD keywordHook)",
        "{",
        "    g_compareBeforeAddMessage = beforeHook;",
        "    g_compareAfterAddMessage = afterHook;",
        "    g_compareSendMessage = sendHook;",
        "    g_compareChooseKeyword = keywordHook;",
        "}",
        "#endif"
    ) -join $newLine
    $patchResults.Add((Add-CompareAnchoredPatch `
        -Path $cpsockSource `
        -RelativePath "CPSock.cpp" `
        -Description "install compare hook storage without changing normal socket state" `
        -Anchor $cpsockGlobalAnchor `
        -Replacement $cpsockGlobalBlock `
        -Marker "g_compareBeforeAddMessage" `
        -Encoding $windows1252))

    $cpsockBeforeAnchor = "`t//srand(time(NULL));"
    $cpsockBeforeBlock = @(
        "#if defined(OPENWYD_COMPARE) && defined(_DEBUG)",
        "`tif (g_compareBeforeAddMessage != NULL &&",
        "`t`t!g_compareBeforeAddMessage(this, pMsg, Size))",
        "`t`treturn FALSE;",
        "#endif",
        "`t//srand(time(NULL));"
    ) -join $newLine
    $patchResults.Add((Add-CompareAnchoredPatch `
        -Path $cpsockSource `
        -RelativePath "CPSock.cpp" `
        -Description "reject direct shadow output before rand and encryption" `
        -Anchor $cpsockBeforeAnchor `
        -Replacement $cpsockBeforeBlock `
        -Marker "!g_compareBeforeAddMessage(this, pMsg, Size)" `
        -Encoding $windows1252))

    $cpsockKeywordAnchor = "`tunsigned char iKeyWord = rand() % 256;"
    $cpsockKeywordBlock = @(
        "`tunsigned char iKeyWord = 0;",
        "#if defined(OPENWYD_COMPARE) && defined(_DEBUG)",
        "`tBOOL useCompareKeyword = FALSE;",
        "`tif (g_compareChooseKeyword != NULL &&",
        "`t`t!g_compareChooseKeyword(this, pMsg, Size, &iKeyWord, &useCompareKeyword))",
        "`t`treturn FALSE;",
        "`tif (!useCompareKeyword)",
        "#endif",
        "`t`tiKeyWord = rand() % 256;"
    ) -join $newLine
    $patchResults.Add((Add-CompareAnchoredPatch `
        -Path $cpsockSource `
        -RelativePath "CPSock.cpp" `
        -Description "use a separate deterministic keyword PRNG only for authenticated pre-pair shadow output" `
        -Anchor $cpsockKeywordAnchor `
        -Replacement $cpsockKeywordBlock `
        -Marker "useCompareKeyword" `
        -Encoding $windows1252))

    $cpsockAfterAnchor = "`tnSendPosition = nSendPosition + Size;"
    $cpsockAfterBlock = @(
        "#if defined(OPENWYD_COMPARE) && defined(_DEBUG)",
        "`tif (g_compareAfterAddMessage != NULL &&",
        "`t`t!g_compareAfterAddMessage(this, nSendPosition, Size))",
        "`t`treturn FALSE;",
        "#endif",
        "",
        "`tnSendPosition = nSendPosition + Size;"
    ) -join $newLine
    $patchResults.Add((Add-CompareAnchoredPatch `
        -Path $cpsockSource `
        -RelativePath "CPSock.cpp" `
        -Description "mirror already encrypted master bytes before send-position advance" `
        -Anchor $cpsockAfterAnchor `
        -Replacement $cpsockAfterBlock `
        -Marker "!g_compareAfterAddMessage(this, nSendPosition, Size)" `
        -Encoding $windows1252))

    $cpsockSendAnchor = "BOOL CPSock::SendMessageA()`n{"
    $cpsockSendBlock = @(
        "#if defined(OPENWYD_COMPARE) && defined(_DEBUG)",
        "BOOL CPSock::SendMessageA()",
        "{",
        "`tif (g_compareSendMessage != NULL)",
        "`t`treturn g_compareSendMessage(this);",
        "`treturn SendMessageARaw(0, NULL, NULL);",
        "}",
        "",
        "BOOL CPSock::SendMessageARaw(int maxBytes, int* bytesSent, int* socketError)",
        "#else",
        "BOOL CPSock::SendMessageA()",
        "#endif",
        "{"
    ) -join $newLine
    $patchResults.Add((Add-CompareAnchoredPatch `
        -Path $cpsockSource `
        -RelativePath "CPSock.cpp" `
        -Description "mirror the actual master SendMessageA boundary without recursive hooks" `
        -Anchor $cpsockSendAnchor `
        -Replacement $cpsockSendBlock `
        -Marker "return g_compareSendMessage(this);" `
        -Encoding $windows1252))

    $cpsockRawResultAnchor = "#ifdef _PACKET_DEBUG`n`tchar temp[256] = { 0, };"
    $cpsockRawResultBlock = @(
        "#if defined(OPENWYD_COMPARE) && defined(_DEBUG)",
        "`tif (bytesSent != NULL)",
        "`t`t*bytesSent = 0;",
        "`tif (socketError != NULL)",
        "`t`t*socketError = 0;",
        "#endif",
        "",
        "#ifdef _PACKET_DEBUG",
        "`tchar temp[256] = { 0, };"
    ) -join $newLine
    $patchResults.Add((Add-CompareAnchoredPatch `
        -Path $cpsockSource `
        -RelativePath "CPSock.cpp" `
        -Description "initialize observable raw-send result fields" `
        -Anchor $cpsockRawResultAnchor `
        -Replacement $cpsockRawResultBlock `
        -Marker "*bytesSent = 0;" `
        -Encoding $windows1252))

    $cpsockRawLimitAnchor = "`t`tint`tLeft = nSendPosition - nSentPosition;"
    $cpsockRawLimitBlock = @(
        "`t`tint`tLeft = nSendPosition - nSentPosition;",
        "#if defined(OPENWYD_COMPARE) && defined(_DEBUG)",
        "`t`tif (maxBytes > 0 && Left > maxBytes)",
        "`t`t`tLeft = maxBytes;",
        "#endif"
    ) -join $newLine
    $patchResults.Add((Add-CompareAnchoredPatch `
        -Path $cpsockSource `
        -RelativePath "CPSock.cpp" `
        -Description "limit shadow retry sends to bytes released by actual master progress" `
        -Anchor $cpsockRawLimitAnchor `
        -Replacement $cpsockRawLimitBlock `
        -Marker "Left = maxBytes;" `
        -Encoding $windows1252))

    $cpsockRawSendResultAnchor = "`t`tint tSend = send(Sock, pSendBuffer + nSentPosition, Left, 0);"
    $cpsockRawSendResultBlock = @(
        "`t`tint tSend = send(Sock, pSendBuffer + nSentPosition, Left, 0);",
        "#if defined(OPENWYD_COMPARE) && defined(_DEBUG)",
        "`t`tif (tSend != SOCKET_ERROR && bytesSent != NULL)",
        "`t`t`t*bytesSent = tSend;",
        "#endif"
    ) -join $newLine
    $patchResults.Add((Add-CompareAnchoredPatch `
        -Path $cpsockSource `
        -RelativePath "CPSock.cpp" `
        -Description "report actual send progress to the paired flush controller" `
        -Anchor $cpsockRawSendResultAnchor `
        -Replacement $cpsockRawSendResultBlock `
        -Marker "*bytesSent = tSend;" `
        -Encoding $windows1252))

    $cpsockRawErrorAnchor = "`t`telse`n`t`t`terr = WSAGetLastError();"
    $cpsockRawErrorBlock = @(
        "`t`telse",
        "`t`t{",
        "`t`t`terr = WSAGetLastError();",
        "#if defined(OPENWYD_COMPARE) && defined(_DEBUG)",
        "`t`t`tif (socketError != NULL)",
        "`t`t`t`t*socketError = err;",
        "#endif",
        "`t`t}"
    ) -join $newLine
    $patchResults.Add((Add-CompareAnchoredPatch `
        -Path $cpsockSource `
        -RelativePath "CPSock.cpp" `
        -Description "report WSAEWOULDBLOCK separately from fatal socket errors" `
        -Anchor $cpsockRawErrorAnchor `
        -Replacement $cpsockRawErrorBlock `
        -Marker "*socketError = err;" `
        -Encoding $windows1252))

    $packetHandler = Join-Path $WorkCodeRoot "TMSrv\PacketHandler.cpp"
    $packetIncludeAnchor = "#include `"SendFunc.h`""
    $packetIncludeBlock = @(
        "#include `"SendFunc.h`"",
        "#include `"OpenWydCompareServer.h`""
    ) -join $newLine
    $patchResults.Add((Add-CompareAnchoredPatch `
        -Path $packetHandler `
        -RelativePath "TMSrv\PacketHandler.cpp" `
        -Description "include deterministic shadow-session hooks" `
        -Anchor $packetIncludeAnchor `
        -Replacement $packetIncludeBlock `
        -Marker "#include `"OpenWydCompareServer.h`"" `
        -Encoding $windows1252))

    $packetEntryAnchor = "`tMSG_STANDARD *std = (MSG_STANDARD *)pMsg;"
    $packetEntryBlock = @(
        "`tMSG_STANDARD *std = (MSG_STANDARD *)pMsg;",
        "",
        "#if defined(OPENWYD_COMPARE) && defined(_DEBUG)",
        "`tif (OpenWydCompareServerBeforeClientMessage(a_iConn, pMsg, isServer))",
        "`t`treturn;",
        "#endif"
    ) -join $newLine
    $patchResults.Add((Add-CompareAnchoredPatch `
        -Path $packetHandler `
        -RelativePath "TMSrv\PacketHandler.cpp" `
        -Description "pair and validate decrypted client input before dispatch" `
        -Anchor $packetEntryAnchor `
        -Replacement $packetEntryBlock `
        -Marker "OpenWydCompareServerBeforeClientMessage" `
        -Encoding $windows1252))

    foreach ($dbRequestPatch in @(
        [ordered]@{
            relativePath = "TMSrv\_MSG_AccountLogin.cpp"
            includeAnchor = "#include `"ProcessClientMessage.h`""
            sendAnchor = "DBServerSocket.SendOneMessage((char*)m, sizeof(MSG_AccountLogin));"
            packetSize = "sizeof(MSG_AccountLogin)"
        },
        [ordered]@{
            relativePath = "TMSrv\_MSG_CharacterLogin.cpp"
            includeAnchor = "#include `"ProcessClientMessage.h`""
            sendAnchor = "DBServerSocket.SendOneMessage((char*)m, sizeof(MSG_CharacterLogin));"
            packetSize = "sizeof(MSG_CharacterLogin)"
        }
    )) {
        $dbRequestPath = Join-Path $WorkCodeRoot $dbRequestPatch.relativePath
        $dbRequestIncludeBlock = @(
            $dbRequestPatch.includeAnchor,
            "#include `"OpenWydCompareServer.h`""
        ) -join $newLine
        $patchResults.Add((Add-CompareAnchoredPatch `
            -Path $dbRequestPath `
            -RelativePath $dbRequestPatch.relativePath `
            -Description "include scoped deterministic DB transport keyword hook" `
            -Anchor $dbRequestPatch.includeAnchor `
            -Replacement $dbRequestIncludeBlock `
            -Marker "#include `"OpenWydCompareServer.h`"" `
            -Encoding $windows1252))

        $dbRequestSendBlock = @(
            "#if defined(OPENWYD_COMPARE) && defined(_DEBUG)",
            "`t{",
            "`t`tOpenWydCompareServerDbKeywordScope compareDbKeywordScope(",
            "`t`t`tconn,",
            "`t`t`treinterpret_cast<char*>(m),",
            "`t`t`t$($dbRequestPatch.packetSize));",
            "`t`tif (!compareDbKeywordScope.IsValid())",
            "`t`t`treturn;",
            "`t`t$($dbRequestPatch.sendAnchor)",
            "`t}",
            "#else",
            "`t$($dbRequestPatch.sendAnchor)",
            "#endif"
        ) -join $newLine
        $patchResults.Add((Add-CompareAnchoredPatch `
            -Path $dbRequestPath `
            -RelativePath $dbRequestPatch.relativePath `
            -Description "scope exactly one TMSrv-to-DBSrv AddMessage for shadow PRNG isolation" `
            -Anchor $dbRequestPatch.sendAnchor `
            -Replacement $dbRequestSendBlock `
            -Marker "OpenWydCompareServerDbKeywordScope compareDbKeywordScope" `
            -Encoding $windows1252))
    }

    $dbHandler = Join-Path $WorkCodeRoot "TMSrv\DataServerPackageHandler.cpp"
    $dbIncludeAnchor = "#include `"SendFunc.h`""
    $dbIncludeBlock = @(
        "#include `"SendFunc.h`"",
        "#include `"OpenWydCompareServer.h`""
    ) -join $newLine
    $patchResults.Add((Add-CompareAnchoredPatch `
        -Path $dbHandler `
        -RelativePath "TMSrv\DataServerPackageHandler.cpp" `
        -Description "include character DB response pairing hooks" `
        -Anchor $dbIncludeAnchor `
        -Replacement $dbIncludeBlock `
        -Marker "#include `"OpenWydCompareServer.h`"" `
        -Encoding $windows1252))

    $dbEntryAnchor = "`tMSG_STANDARD *std = (MSG_STANDARD *)Msg;"
    $dbEntryBlock = @(
        "#if defined(OPENWYD_COMPARE) && defined(_DEBUG)",
        "`tif (OpenWydCompareServerBeforeDbMessage(Msg))",
        "`t`treturn;",
        "#endif",
        "",
        "`tMSG_STANDARD *std = (MSG_STANDARD *)Msg;"
    ) -join $newLine
    $patchResults.Add((Add-CompareAnchoredPatch `
        -Path $dbHandler `
        -RelativePath "TMSrv\DataServerPackageHandler.cpp" `
        -Description "hold and compare both character DB snapshots" `
        -Anchor $dbEntryAnchor `
        -Replacement $dbEntryBlock `
        -Marker "OpenWydCompareServerBeforeDbMessage" `
        -Encoding $windows1252))

    $accountResponseAnchor = "pUser[conn].cSock.SendOneMessage((char*)m, sizeof(MSG_DBCNFAccountLogin));"
    $accountResponseBlock = @(
        "#if defined(OPENWYD_COMPARE) && defined(_DEBUG)",
        "`tif (!OpenWydCompareServerBeforeAccountLoginResponse(conn, m->AccountName))",
        "`t`treturn;",
        "#endif",
        "",
        "`t$accountResponseAnchor"
    ) -join $newLine
    $patchResults.Add((Add-CompareAnchoredPatch `
        -Path $dbHandler `
        -RelativePath "TMSrv\DataServerPackageHandler.cpp" `
        -Description "pre-bind authenticated compare role before encrypting the official account-login response" `
        -Anchor $accountResponseAnchor `
        -Replacement $accountResponseBlock `
        -Marker "OpenWydCompareServerBeforeAccountLoginResponse" `
        -Encoding $windows1252))

    $accountSuccessAnchor = "if (BILLING > 0 && IsFree(&m->SelChar) != 0)"
    $accountSuccessBlock = @(
        "#if defined(OPENWYD_COMPARE) && defined(_DEBUG)",
        "`tif (!OpenWydCompareServerAfterAccountLogin(conn))",
        "`t`treturn;",
        "#endif",
        "",
        "`t$accountSuccessAnchor"
    ) -join $newLine
    $patchResults.Add((Add-CompareAnchoredPatch `
        -Path $dbHandler `
        -RelativePath "TMSrv\DataServerPackageHandler.cpp" `
        -Description "bind compare roles only after official DBSrv account-login success" `
        -Anchor $accountSuccessAnchor `
        -Replacement $accountSuccessBlock `
        -Marker "OpenWydCompareServerAfterAccountLogin(conn)" `
        -Encoding $windows1252))

    $accountOrderText = [IO.File]::ReadAllText($dbHandler, $windows1252)
    $accountCaseStartIndex = $accountOrderText.IndexOf(
        "case _MSG_DBCNFAccountLogin:",
        [StringComparison]::Ordinal)
    $accountCaseEndIndex = if ($accountCaseStartIndex -ge 0) {
        $accountOrderText.IndexOf(
            "#pragma endregion",
            $accountCaseStartIndex,
            [StringComparison]::Ordinal)
    }
    else {
        -1
    }
    $accountPrebindIndex = if ($accountCaseStartIndex -ge 0) {
        $accountOrderText.IndexOf(
            "OpenWydCompareServerBeforeAccountLoginResponse(conn, m->AccountName)",
            $accountCaseStartIndex,
            [StringComparison]::Ordinal)
    }
    else {
        -1
    }
    $accountResponseIndex = if ($accountPrebindIndex -ge 0) {
        $accountOrderText.IndexOf(
            "pUser[conn].cSock.SendOneMessage((char*)m, sizeof(MSG_DBCNFAccountLogin));",
            $accountPrebindIndex,
            [StringComparison]::Ordinal)
    }
    else {
        -1
    }
    $accountModeIndex = if ($accountResponseIndex -ge 0) {
        $accountOrderText.IndexOf(
            "pUser[conn].Mode = USER_SELCHAR;",
            $accountResponseIndex,
            [StringComparison]::Ordinal)
    }
    else {
        -1
    }
    $accountPostbindIndex = if ($accountModeIndex -ge 0) {
        $accountOrderText.IndexOf(
            "OpenWydCompareServerAfterAccountLogin(conn)",
            $accountModeIndex,
            [StringComparison]::Ordinal)
    }
    else {
        -1
    }
    if ($accountCaseStartIndex -lt 0 -or
        $accountCaseEndIndex -le $accountCaseStartIndex -or
        $accountPrebindIndex -le $accountCaseStartIndex -or
        $accountResponseIndex -le $accountPrebindIndex -or
        $accountModeIndex -le $accountResponseIndex -or
        $accountPostbindIndex -le $accountModeIndex -or
        $accountPostbindIndex -ge $accountCaseEndIndex) {
        throw "Compare account-login hook order is invalid inside _MSG_DBCNFAccountLogin: expected prebind < response < USER_SELCHAR < postbind"
    }
    $patchResults.Add([ordered]@{
        file = "TMSrv\DataServerPackageHandler.cpp"
        patch = "verify authenticated role hook ordering"
        result = "verified"
        order = "prebind < response < USER_SELCHAR < postbind"
    })

    $tmServer = Join-Path $WorkCodeRoot "TMSrv\Server.cpp"
    $serverIncludeAnchor = "#include `"CReadFiles.h`""
    $serverIncludeBlock = @(
        "#include `"CReadFiles.h`"",
        "#include `"OpenWydCompareServer.h`""
    ) -join $newLine
    $patchResults.Add((Add-CompareAnchoredPatch `
        -Path $tmServer `
        -RelativePath "TMSrv\Server.cpp" `
        -Description "include compare lifecycle hooks" `
        -Anchor $serverIncludeAnchor `
        -Replacement $serverIncludeBlock `
        -Marker "#include `"OpenWydCompareServer.h`"" `
        -Encoding $windows1252))

    $timerAnchor = "`tcase WM_TIMER:`n`t{"
    $timerBlock = @(
        "`tcase WM_TIMER:",
        "`t{",
        "#if defined(OPENWYD_COMPARE) && defined(_DEBUG)",
        "`t`tOpenWydCompareServerTick();",
        "#endif"
    ) -join $newLine
    $patchResults.Add((Add-CompareAnchoredPatch `
        -Path $tmServer `
        -RelativePath "TMSrv\Server.cpp" `
        -Description "enforce pair timeouts and world invariants on server timer" `
        -Anchor $timerAnchor `
        -Replacement $timerBlock `
        -Marker "OpenWydCompareServerTick();" `
        -Encoding $windows1252))

    $closeAnchor = "void CloseUser(int conn)`n{"
    $closeBlock = @(
        "void CloseUser(int conn)",
        "{",
        "#if defined(OPENWYD_COMPARE) && defined(_DEBUG)",
        "`tOpenWydCompareServerBeforeCloseUser(conn);",
        "#endif"
    ) -join $newLine
    $patchResults.Add((Add-CompareAnchoredPatch `
        -Path $tmServer `
        -RelativePath "TMSrv\Server.cpp" `
        -Description "close paired sockets as one lifecycle" `
        -Anchor $closeAnchor `
        -Replacement $closeBlock `
        -Marker "OpenWydCompareServerBeforeCloseUser(conn);" `
        -Encoding $windows1252))

    return $patchResults.ToArray()
}

function Get-ProjectCppSources {
    param(
        [Parameter(Mandatory = $true)]
        [string]$ProjectName,

        [Parameter(Mandatory = $true)]
        [string]$WorkCodeRoot
    )

    $projectDirectory = Join-Path $WorkCodeRoot $ProjectName
    $projectPath = Join-Path $projectDirectory "$ProjectName.vcxproj"
    Assert-File $projectPath "$ProjectName vcxproj"

    [xml]$projectXml = [IO.File]::ReadAllText($projectPath)
    $namespace = New-Object Xml.XmlNamespaceManager($projectXml.NameTable)
    $namespace.AddNamespace("msb", "http://schemas.microsoft.com/developer/msbuild/2003")
    $compileNodes = @($projectXml.SelectNodes("//msb:ClCompile[@Include]", $namespace))
    if ($compileNodes.Count -eq 0) {
        throw "$ProjectName vcxproj has no ClCompile entries: $projectPath"
    }

    $sources = New-Object Collections.Generic.List[object]
    $excluded = New-Object Collections.Generic.List[object]
    foreach ($node in $compileNodes) {
        $include = [string]$node.Include
        if ($include.IndexOfAny([char[]]@("`0", "`r", "`n", '"', '*', '?')) -ge 0) {
            throw "$ProjectName contains an unsafe ClCompile path: $include"
        }
        if (-not [IO.Path]::GetExtension($include).Equals(".cpp", [StringComparison]::OrdinalIgnoreCase)) {
            throw "$ProjectName contains a non-.cpp ClCompile entry: $include"
        }

        $candidate = Get-FullPath (Join-Path $projectDirectory $include)
        if (-not (Test-PathWithin $candidate $WorkCodeRoot)) {
            throw "$ProjectName source escapes the copied Code root: $include"
        }
        $relative = Get-RelativePath $WorkCodeRoot $candidate

        if ($ProjectName -eq "TMSrv" -and
            $relative.Equals("TMSrv\DialogConfigExtra.cpp", [StringComparison]::OrdinalIgnoreCase)) {
            $excluded.Add([ordered]@{
                path = $relative
                reason = "dead MFC dialog; its include and all uses in TMSrv Server.cpp are commented"
            })
            continue
        }

        if (-not (Test-Path -LiteralPath $candidate -PathType Leaf)) {
            if ($ProjectName -eq "TMSrv" -and
                $relative.Equals("TMSrv\Nyerds.cpp", [StringComparison]::OrdinalIgnoreCase)) {
                $excluded.Add([ordered]@{
                    path = $relative
                    reason = "stale vcxproj entry; file is absent from the supplied source"
                })
                continue
            }
            throw "$ProjectName source listed by vcxproj is missing: $relative"
        }

        $sources.Add([ordered]@{
            path = $relative
            fullPath = $candidate
            sha256 = (Get-FileHash -Algorithm SHA256 -LiteralPath $candidate).Hash
        })
    }

    $collisions = @(
        $sources |
            Group-Object { [IO.Path]::GetFileNameWithoutExtension($_.path).ToLowerInvariant() } |
            Where-Object Count -gt 1
    )
    if ($collisions.Count -ne 0) {
        throw "$ProjectName has object basename collisions: $($collisions[0].Group.path -join ', ')"
    }

    $expectedSourceCount = if ($ProjectName -eq "DBSrv") { 9 } else { 127 }
    if ($sources.Count -ne $expectedSourceCount) {
        throw "$ProjectName source manifest changed: expected $expectedSourceCount .cpp files, got $($sources.Count)."
    }

    $resourceNodes = @($projectXml.SelectNodes("//msb:ResourceCompile[@Include]", $namespace))
    $excludedResources = New-Object Collections.Generic.List[object]
    foreach ($resourceNode in $resourceNodes) {
        $resourceInclude = [string]$resourceNode.Include
        if ($resourceInclude.IndexOfAny([char[]]@("`0", "`r", "`n", '"', '*', '?')) -ge 0) {
            throw "$ProjectName contains an unsafe ResourceCompile path: $resourceInclude"
        }
        $resourcePath = Get-FullPath (Join-Path $projectDirectory $resourceInclude)
        if (-not (Test-PathWithin $resourcePath $WorkCodeRoot)) {
            throw "$ProjectName resource escapes the copied Code root: $resourceInclude"
        }
        $excludedResources.Add([ordered]@{
            path = Get-RelativePath $WorkCodeRoot $resourcePath
            reason = "GUI icon/menu/resource data is not required by the headless comparison server runtime"
        })
    }

    return [ordered]@{
        project = $projectPath
        sources = $sources.ToArray()
        excluded = $excluded.ToArray()
        excludedResources = $excludedResources.ToArray()
    }
}

function Set-RuntimeLoopbackConfiguration {
    param(
        [Parameter(Mandatory = $true)]
        [string]$RuntimeServerRoot
    )

    $relativeFiles = @(
        "Common\Settings\config.json",
        "Common\serverlist.txt",
        "DBSrv\run\Config\config.json",
        "DBSrv\run\admin.txt",
        "DBSrv\run\localip.txt",
        "DBSrv\run\redirect.sample.txt",
        "DBSrv\run\serverlist.txt",
        "TMSrv\run\Config\config.json",
        "TMSrv\run\admin.txt",
        "TMSrv\run\localip.txt",
        "TMSrv\run\serverlist.txt"
    )
    $windows1252 = [Text.Encoding]::GetEncoding(1252)
    $results = New-Object Collections.Generic.List[object]
    foreach ($relative in $relativeFiles) {
        $path = Join-Path $RuntimeServerRoot $relative
        if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
            $results.Add([ordered]@{
                file = $relative
                result = "not-present"
                replacements = 0
            })
            continue
        }

        $text = [IO.File]::ReadAllText($path, $windows1252)
        $matches = [Text.RegularExpressions.Regex]::Matches(
            $text,
            "(?<![0-9])(?:[0-9]{1,3}\.){3}[0-9]{1,3}(?![0-9])"
        )
        $rewritten = [Text.RegularExpressions.Regex]::Replace(
            $text,
            "(?<![0-9])(?:[0-9]{1,3}\.){3}[0-9]{1,3}(?![0-9])",
            "127.0.0.1"
        )
        [IO.File]::WriteAllText($path, $rewritten, $windows1252)
        $results.Add([ordered]@{
            file = $relative
            result = "loopback"
            replacements = $matches.Count
        })
    }

    foreach ($required in @(
        "DBSrv\run\serverlist.txt",
        "DBSrv\run\localip.txt",
        "TMSrv\run\serverlist.txt",
        "TMSrv\run\localip.txt"
    )) {
        $path = Join-Path $RuntimeServerRoot $required
        Assert-File $path "required loopback runtime configuration"
        $text = [IO.File]::ReadAllText($path, $windows1252)
        if ($text.IndexOf("127.0.0.1", [StringComparison]::Ordinal) -lt 0) {
            throw "Runtime configuration was not rewritten to loopback: $path"
        }
    }

    return $results.ToArray()
}

function Get-FileInventory {
    param(
        [Parameter(Mandatory = $true)]
        [string]$Root
    )

    return @(
        Get-ChildItem -LiteralPath $Root -File -Recurse -Force |
            Sort-Object FullName |
            ForEach-Object {
                [ordered]@{
                    path = Get-RelativePath $Root $_.FullName
                    size = $_.Length
                    sha256 = (Get-FileHash -Algorithm SHA256 -LiteralPath $_.FullName).Hash
                }
            }
    )
}

function Assert-FileInventoriesEqual {
    param(
        [Parameter(Mandatory = $true)]
        [object[]]$Expected,

        [Parameter(Mandatory = $true)]
        [object[]]$Actual,

        [Parameter(Mandatory = $true)]
        [string]$Description
    )

    if ($Expected.Count -ne $Actual.Count) {
        throw "$Description file count changed: expected $($Expected.Count), actual $($Actual.Count)."
    }
    for ($index = 0; $index -lt $Expected.Count; ++$index) {
        $left = $Expected[$index]
        $right = $Actual[$index]
        if (-not ([string]$left.path).Equals(
                [string]$right.path,
                [StringComparison]::OrdinalIgnoreCase
            ) -or
            [long]$left.size -ne [long]$right.size -or
            -not ([string]$left.sha256).Equals(
                [string]$right.sha256,
                [StringComparison]::OrdinalIgnoreCase
            )) {
            throw "$Description inventory mismatch at index ${index}: expected $($left.path), actual $($right.path)."
        }
    }
}

function Get-ValidatedStateSnapshotInventory {
    param(
        [Parameter(Mandatory = $true)]
        [string]$Root,

        [Parameter(Mandatory = $true)]
        [string[]]$Accounts
    )

    $requiredDirectories = @("account", "char", "capsule")
    $topLevel = @(Get-ChildItem -LiteralPath $Root -Force | Sort-Object Name)
    if ($topLevel.Count -ne $requiredDirectories.Count) {
        throw "StateSnapshotRoot must contain exactly account, char, and capsule directories: $Root"
    }
    foreach ($requiredDirectory in $requiredDirectories) {
        $matches = @(
            $topLevel |
                Where-Object {
                    $_.PSIsContainer -and
                    $_.Name.Equals($requiredDirectory, [StringComparison]::OrdinalIgnoreCase)
                }
        )
        if ($matches.Count -ne 1) {
            throw "StateSnapshotRoot must contain exactly account, char, and capsule directories: $Root"
        }
    }

    foreach ($account in $Accounts) {
        $accountPath = Join-Path $Root "account\$($account.Substring(0, 1))\$account"
        Assert-File $accountPath "comparison account in supplied state snapshot"
    }

    $inventory = @(Get-FileInventory $Root)
    if ($inventory.Count -eq 0) {
        throw "StateSnapshotRoot contains no flat-file state: $Root"
    }
    foreach ($entry in $inventory) {
        $path = Join-Path $Root ([string]$entry.path)
        if (Test-IsPortableExecutable $path) {
            throw "Portable executable found in supplied flat-file state snapshot: $path"
        }
    }
    return $inventory
}

function Get-StringSha256 {
    param(
        [Parameter(Mandatory = $true)]
        [string]$Value
    )

    $sha = [Security.Cryptography.SHA256]::Create()
    try {
        $bytes = [Text.Encoding]::UTF8.GetBytes($Value)
        return ([BitConverter]::ToString($sha.ComputeHash($bytes))).Replace("-", "")
    }
    finally {
        $sha.Dispose()
    }
}

function Get-CppFunctionDefinition {
    param(
        [Parameter(Mandatory = $true)]
        [string]$Text,

        [Parameter(Mandatory = $true)]
        [string]$Signature,

        [Parameter(Mandatory = $true)]
        [string]$SourceDescription
    )

    $start = $Text.IndexOf($Signature, [StringComparison]::Ordinal)
    if ($start -lt 0 -or
        $Text.IndexOf($Signature, $start + $Signature.Length, [StringComparison]::Ordinal) -ge 0) {
        throw "Function signature is missing or ambiguous in ${SourceDescription}: $Signature"
    }
    $brace = $Text.IndexOf("{", $start, [StringComparison]::Ordinal)
    if ($brace -lt 0) {
        throw "Function body is missing in ${SourceDescription}: $Signature"
    }

    $depth = 0
    $state = "code"
    $escaped = $false
    for ($index = $brace; $index -lt $Text.Length; $index++) {
        $character = $Text[$index]
        $next = if ($index + 1 -lt $Text.Length) { $Text[$index + 1] } else { [char]0 }

        if ($state -eq "line-comment") {
            if ($character -eq "`n") {
                $state = "code"
            }
            continue
        }
        if ($state -eq "block-comment") {
            if ($character -eq "*" -and $next -eq "/") {
                $state = "code"
                $index++
            }
            continue
        }
        if ($state -eq "string") {
            if ($escaped) {
                $escaped = $false
            }
            elseif ($character -eq "\") {
                $escaped = $true
            }
            elseif ($character -eq '"') {
                $state = "code"
            }
            continue
        }
        if ($state -eq "character") {
            if ($escaped) {
                $escaped = $false
            }
            elseif ($character -eq "\") {
                $escaped = $true
            }
            elseif ($character -eq "'") {
                $state = "code"
            }
            continue
        }

        if ($character -eq "/" -and $next -eq "/") {
            $state = "line-comment"
            $index++
            continue
        }
        if ($character -eq "/" -and $next -eq "*") {
            $state = "block-comment"
            $index++
            continue
        }
        if ($character -eq '"') {
            $state = "string"
            continue
        }
        if ($character -eq "'") {
            $state = "character"
            continue
        }
        if ($character -eq "{") {
            $depth++
            continue
        }
        if ($character -eq "}") {
            $depth--
            if ($depth -eq 0) {
                return $Text.Substring($start, $index - $start + 1)
            }
        }
    }

    throw "Unterminated function body in ${SourceDescription}: $Signature"
}

function Get-CppDataDefinition {
    param(
        [Parameter(Mandatory = $true)]
        [string]$Text,

        [Parameter(Mandatory = $true)]
        [string]$Marker,

        [Parameter(Mandatory = $true)]
        [string]$Terminator,

        [Parameter(Mandatory = $true)]
        [string]$SourceDescription
    )

    $start = $Text.IndexOf($Marker, [StringComparison]::Ordinal)
    if ($start -lt 0 -or
        $Text.IndexOf($Marker, $start + $Marker.Length, [StringComparison]::Ordinal) -ge 0) {
        throw "Data definition is missing or ambiguous in ${SourceDescription}: $Marker"
    }
    $end = $Text.IndexOf($Terminator, $start, [StringComparison]::Ordinal)
    if ($end -lt 0) {
        throw "Data definition terminator is missing in ${SourceDescription}: $Marker"
    }
    return $Text.Substring($start, $end - $start + $Terminator.Length)
}

function Write-OfficialAccountPrimitivesSource {
    param(
        [Parameter(Mandatory = $true)]
        [string]$WorkCodeRoot,

        [Parameter(Mandatory = $true)]
        [string]$Path
    )

    $windows1252 = [Text.Encoding]::GetEncoding(1252)
    $basedefPath = Join-Path $WorkCodeRoot "Basedef.cpp"
    $cFileDbPath = Join-Path $WorkCodeRoot "DBSrv\CFileDB.cpp"
    $basedefText = [IO.File]::ReadAllText($basedefPath, $windows1252)
    $cFileDbText = [IO.File]::ReadAllText($cFileDbPath, $windows1252)
    $definitions = @(
        (Get-CppDataDefinition $basedefText "unsigned char KorFirst[36]" "};" "Basedef.cpp"),
        (Get-CppDataDefinition $basedefText "int KorIndex[19]" ";" "Basedef.cpp"),
        (Get-CppFunctionDefinition $basedefText "void BASE_GetFirstKey(" "Basedef.cpp"),
        (Get-CppFunctionDefinition $cFileDbText "CFileDB::CFileDB()" "DBSrv\CFileDB.cpp"),
        (Get-CppFunctionDefinition $cFileDbText "CFileDB::~CFileDB()" "DBSrv\CFileDB.cpp"),
        (Get-CppFunctionDefinition $cFileDbText "int CFileDB::AddAccount(" "DBSrv\CFileDB.cpp"),
        (Get-CppFunctionDefinition $cFileDbText "int CFileDB::DBWriteAccount(" "DBSrv\CFileDB.cpp"),
        (Get-CppFunctionDefinition $cFileDbText "int CFileDB::DBReadAccount(" "DBSrv\CFileDB.cpp")
    )
    $header = @'
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "DBSrv/CFileDB.h"

void Log(char* first, char* second, unsigned int ip);

'@
    $generated = $header + ($definitions -join "`r`n`r`n") + "`r`n"
    $null = Write-TextFileIfChanged $Path $generated $windows1252
    return [ordered]@{
        generatedSource = $Path
        generatedSha256 = (Get-FileHash -Algorithm SHA256 -LiteralPath $Path).Hash
        originalSources = @(
            [ordered]@{
                path = $basedefPath
                sha256 = (Get-FileHash -Algorithm SHA256 -LiteralPath $basedefPath).Hash
                extracted = @("KorFirst", "KorIndex", "BASE_GetFirstKey")
            },
            [ordered]@{
                path = $cFileDbPath
                sha256 = (Get-FileHash -Algorithm SHA256 -LiteralPath $cFileDbPath).Hash
                extracted = @(
                    "CFileDB::CFileDB",
                    "CFileDB::~CFileDB",
                    "CFileDB::AddAccount",
                    "CFileDB::DBWriteAccount",
                    "CFileDB::DBReadAccount"
                )
            }
        )
    }
}

function Write-AccountProvisionerSource {
    param(
        [Parameter(Mandatory = $true)]
        [string]$Path
    )

    $source = @'
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <direct.h>
#include <errno.h>
#include <io.h>
#include <new>
#include <stdio.h>
#include <string.h>

#include "DBSrv/CFileDB.h"

void Log(char* first, char* second, unsigned int ip)
{
    fprintf(stderr, "CFileDB: %s | %s | %u\n",
        first ? first : "", second ? second : "", ip);
}

static bool BuildAccountPath(const char* account, char* output, size_t outputSize)
{
    char upper[ACCOUNTNAME_LENGTH] = {0};
    char first[128] = {0};
    strncpy(upper, account, ACCOUNTNAME_LENGTH - 1);
    _strupr(upper);
    BASE_GetFirstKey(upper, first);
    return _snprintf(output, outputSize, "./account/%s/%s", first, upper) > 0;
}

static bool EnsureAccountDirectory(const char* account)
{
    char upper[ACCOUNTNAME_LENGTH] = {0};
    char first[128] = {0};
    char directory[256] = {0};
    strncpy(upper, account, ACCOUNTNAME_LENGTH - 1);
    _strupr(upper);
    BASE_GetFirstKey(upper, first);
    if (_mkdir("./account") != 0 && errno != EEXIST)
        return false;
    _snprintf(directory, sizeof(directory), "./account/%s", first);
    return _mkdir(directory) == 0 || errno == EEXIST;
}

static void NormalizeAccountForCompare(STRUCT_ACCOUNTFILE* account)
{
    memset(account->Info.AccountName, 0, sizeof(account->Info.AccountName));
    for (int slot = 0; slot < MOB_PER_ACCOUNT; ++slot)
        memset(account->Char[slot].MobName, 0, sizeof(account->Char[slot].MobName));
}

static void SetFixtureItem(STRUCT_ITEM* item, short index)
{
    memset(item, 0, sizeof(*item));
    item->sIndex = index;
}

static bool PrepareFieldFixtureAccount(STRUCT_ACCOUNTFILE* account)
{
    const short fixtureLevel = 400;
    const short fixtureStat = 500;
    const int fixtureVital = 5000;
    const int fixtureCoin = 1000000;

    for (int slot = 0; slot < MOB_PER_ACCOUNT; ++slot)
    {
        STRUCT_MOB* mob = &account->Char[slot];
        if (mob->MobName[0] == 0 || mob->Class != slot)
            return false;

        mob->SPX = 2096;
        mob->SPY = 2096;
        mob->Coin = fixtureCoin;
        mob->BaseScore.Level = fixtureLevel;
        mob->BaseScore.MaxHp = fixtureVital;
        mob->BaseScore.MaxMp = fixtureVital;
        mob->BaseScore.Hp = fixtureVital;
        mob->BaseScore.Mp = fixtureVital;
        mob->BaseScore.Str = fixtureStat;
        mob->BaseScore.Int = fixtureStat;
        mob->BaseScore.Dex = fixtureStat;
        mob->BaseScore.Con = fixtureStat;
        mob->CurrentScore = mob->BaseScore;

        // The normal skill book is class-relative and occupies bits 0..23.
        // Advanced/soul flags stay clear so ordinary class-skill scenarios do
        // not silently enter a different official progression path.
        mob->Learned[0] = 0x00FFFFFFu;
        mob->Learned[1] = 0u;
        mob->ScoreBonus = 0;
        mob->SpecialBonus = 0;
        mob->SkillBonus = 0;

        for (int index = 0; index < 4; ++index)
            mob->SkillBar[index] = static_cast<char>(index);
        for (int index = 0; index < 16; ++index)
            account->ShortSkill[slot][index] =
                static_cast<unsigned char>(index + 4);

        memset(mob->Carry, 0, sizeof(mob->Carry));
        SetFixtureItem(&mob->Carry[0], 801);
        SetFixtureItem(&mob->Carry[1], 2426);
        SetFixtureItem(&mob->Carry[2], 2366);
        memset(
            account->affect[slot],
            0,
            sizeof(account->affect[slot]));
    }
    return true;
}

int main(int argc, char** argv)
{
    bool validateExisting =
        argc == 5 && strcmp(argv[1], "--validate-existing") == 0;
    bool prepareFieldFixture =
        argc == 5 && strcmp(argv[1], "--prepare-field-fixture") == 0;
    bool synchronizeExisting =
        argc == 5 && strcmp(argv[1], "--synchronize-existing") == 0;
    bool synchronizeGameplay = synchronizeExisting || prepareFieldFixture;
    bool useExisting =
        validateExisting || synchronizeGameplay;
    bool createAccounts = argc == 4;
    if (!useExisting && !createAccounts)
    {
        fprintf(stderr,
            "usage: provision_compare_accounts ACCOUNT1 ACCOUNT2 PASSWORD\n"
            "   or: provision_compare_accounts --validate-existing ACCOUNT1 ACCOUNT2 PASSWORD\n"
            "   or: provision_compare_accounts --synchronize-existing ACCOUNT1 ACCOUNT2 PASSWORD\n"
            "   or: provision_compare_accounts --prepare-field-fixture ACCOUNT1 ACCOUNT2 PASSWORD\n");
        return 2;
    }

    // CFileDB::AddAccount predates const-correctness and declares its string
    // inputs as mutable char pointers. argv already owns writable buffers, so
    // preserve that official signature without a const_cast.
    char* firstAccount = useExisting ? argv[2] : argv[1];
    char* secondAccount = useExisting ? argv[3] : argv[2];
    char* password = useExisting ? argv[4] : argv[3];
    char firstPath[256] = {0};
    char secondPath[256] = {0};
    if (!BuildAccountPath(firstAccount, firstPath, sizeof(firstPath)) ||
        !BuildAccountPath(secondAccount, secondPath, sizeof(secondPath)) ||
        (createAccounts &&
            (!EnsureAccountDirectory(firstAccount) ||
             !EnsureAccountDirectory(secondAccount))))
    {
        fprintf(stderr, "could not prepare official account directories\n");
        return 3;
    }
    if (useExisting &&
        (_access(firstPath, 0) != 0 || _access(secondPath, 0) != 0))
    {
        fprintf(stderr, "comparison account is missing from supplied state\n");
        return 4;
    }
    if (createAccounts &&
        (_access(firstPath, 0) == 0 || _access(secondPath, 0) == 0))
    {
        fprintf(stderr, "refusing to overwrite an existing comparison account\n");
        return 4;
    }

    CFileDB* database = new (std::nothrow) CFileDB();
    if (!database)
        return 5;

    if (createAccounts)
    {
        char realName[] = "OpenWyd Compare";
        char email[] = "compare@invalid";
        char telephone[] = "local";
        char address[] = "local";
        int firstCreated = database->AddAccount(
            firstAccount, password, realName, 0, 0, email, telephone, address, 0);
        int secondCreated = database->AddAccount(
            secondAccount, password, realName, 0, 0, email, telephone, address, 0);
        if (!firstCreated || !secondCreated)
        {
            fprintf(stderr, "CFileDB::AddAccount failed (%d, %d)\n",
                firstCreated, secondCreated);
            delete database;
            return 6;
        }
    }

    STRUCT_ACCOUNTFILE first = {};
    STRUCT_ACCOUNTFILE second = {};
    strncpy(first.Info.AccountName, firstAccount, ACCOUNTNAME_LENGTH - 1);
    strncpy(second.Info.AccountName, secondAccount, ACCOUNTNAME_LENGTH - 1);
    if (!database->DBReadAccount(&first) || !database->DBReadAccount(&second))
    {
        fprintf(stderr, "CFileDB::DBReadAccount validation failed\n");
        delete database;
        return 7;
    }
    if (_stricmp(first.Info.AccountName, firstAccount) != 0 ||
        _stricmp(second.Info.AccountName, secondAccount) != 0)
    {
        fprintf(stderr, "account identity validation failed\n");
        delete database;
        return 8;
    }

    bool passwordsMatch =
        strncmp(first.Info.AccountPass, password, ACCOUNTPASS_LENGTH) == 0 &&
        strncmp(second.Info.AccountPass, password, ACCOUNTPASS_LENGTH) == 0;
    if (!passwordsMatch)
    {
        fprintf(stderr, "comparison account password validation failed\n");
        delete database;
        return 10;
    }

    if (synchronizeGameplay)
    {
        char secondIdentity[ACCOUNTNAME_LENGTH] = {0};
        char secondCharacterNames[MOB_PER_ACCOUNT][NAME_LENGTH] = {{0}};
        memcpy(secondIdentity, second.Info.AccountName, sizeof(secondIdentity));
        for (int slot = 0; slot < MOB_PER_ACCOUNT; ++slot)
        {
            memcpy(
                secondCharacterNames[slot],
                second.Char[slot].MobName,
                sizeof(secondCharacterNames[slot]));
        }

        second = first;
        memcpy(second.Info.AccountName, secondIdentity, sizeof(secondIdentity));
        for (int slot = 0; slot < MOB_PER_ACCOUNT; ++slot)
        {
            memcpy(
                second.Char[slot].MobName,
                secondCharacterNames[slot],
                sizeof(secondCharacterNames[slot]));
        }
        if (prepareFieldFixture &&
            (!PrepareFieldFixtureAccount(&first) ||
             !PrepareFieldFixtureAccount(&second)))
        {
            fprintf(
                stderr,
                "field fixture requires populated TK/FM/BM/HT slots in class order\n");
            delete database;
            return 13;
        }
        if (prepareFieldFixture && !database->DBWriteAccount(&first))
        {
            fprintf(stderr, "CFileDB::DBWriteAccount first fixture failed\n");
            delete database;
            return 14;
        }
        if (!database->DBWriteAccount(&second))
        {
            fprintf(stderr, "CFileDB::DBWriteAccount synchronization failed\n");
            delete database;
            return 11;
        }

        memset(&second, 0, sizeof(second));
        strncpy(
            second.Info.AccountName,
            secondAccount,
            ACCOUNTNAME_LENGTH - 1);
        if (!database->DBReadAccount(&second) ||
            _stricmp(second.Info.AccountName, secondAccount) != 0)
        {
            fprintf(stderr, "synchronized account reread failed\n");
            delete database;
            return 12;
        }
        if (prepareFieldFixture)
        {
            memset(&first, 0, sizeof(first));
            strncpy(
                first.Info.AccountName,
                firstAccount,
                ACCOUNTNAME_LENGTH - 1);
            if (!database->DBReadAccount(&first) ||
                _stricmp(first.Info.AccountName, firstAccount) != 0)
            {
                fprintf(stderr, "first fixture account reread failed\n");
                delete database;
                return 15;
            }
        }
    }

    NormalizeAccountForCompare(&first);
    NormalizeAccountForCompare(&second);
    bool equivalent = memcmp(&first, &second, sizeof(STRUCT_ACCOUNTFILE)) == 0;
    printf(
        "{\"mode\":\"%s\",\"created\":%s,\"passwordsMatch\":%s,"
        "\"equivalent\":%s,\"fieldFixture\":%s,\"normalization\":"
        "\"AccountName,Char[].MobName\","
        "\"accountFileSize\":%u}\n",
        prepareFieldFixture
            ? "prepare-field-fixture"
            : (synchronizeExisting
                ? "synchronize-existing"
                : (validateExisting ? "validate-existing" : "create")),
        createAccounts ? "true" : "false",
        passwordsMatch ? "true" : "false",
        equivalent ? "true" : "false",
        prepareFieldFixture ? "true" : "false",
        (unsigned int)sizeof(STRUCT_ACCOUNTFILE));
    delete database;
    if (!passwordsMatch)
        return 10;
    return equivalent ? 0 : 9;
}
'@
    $null = Write-TextFileIfChanged `
        $Path `
        $source `
        (New-Object Text.UTF8Encoding($false))
}

function Assert-ServerStopped {
    $processes = @(Get-Process -Name "DBSrv", "TMSrv" -ErrorAction SilentlyContinue)
    if ($processes.Count -ne 0) {
        throw "Stop DBSrv and TMSrv before restoring the baseline snapshot."
    }

    $ports = @(
        [Net.NetworkInformation.IPGlobalProperties]::GetIPGlobalProperties().GetActiveTcpListeners() |
            Where-Object { $_.Port -in @(7514, 8281, 8895) }
    )
    if ($ports.Count -ne 0) {
        throw "Server port is still listening; refusing snapshot restore: $($ports.Port -join ', ')"
    }
}

if ([string]::IsNullOrWhiteSpace($RepoRoot)) {
    $RepoRoot = Split-Path -Parent $PSScriptRoot
}
$RepoRoot = Get-FullPath $RepoRoot
Assert-NotFileSystemRoot $RepoRoot "repository root"
Assert-Directory $RepoRoot "repository root"
Assert-Directory (Join-Path $RepoRoot ".git") "repository .git directory"

$artifactsRoot = Get-FullPath (Join-Path $RepoRoot "artifacts")
if ([string]::IsNullOrWhiteSpace($OutputRoot)) {
    $OutputRoot = Join-Path $artifactsRoot "server-stack\source-build"
}
$OutputRoot = Get-FullPath $OutputRoot $RepoRoot
Assert-NotFileSystemRoot $OutputRoot "output root"
if (-not (Test-PathWithin $OutputRoot $artifactsRoot) -or
    $OutputRoot.Equals($artifactsRoot, [StringComparison]::OrdinalIgnoreCase)) {
    throw "OutputRoot must be a strict descendant of the repository artifacts directory: $artifactsRoot"
}
foreach ($reservedArtifactRoot in @(
    (Join-Path $artifactsRoot "server-stack\input"),
    (Join-Path $artifactsRoot "server-stack\reference"),
    (Join-Path $artifactsRoot "server-stack\snapshots"),
    (Join-Path $artifactsRoot "server-stack\work\Source")
)) {
    if (Test-PathWithin $OutputRoot $reservedArtifactRoot) {
        throw "OutputRoot is inside a reserved source/reference/data area: $reservedArtifactRoot"
    }
}

$sentinelPath = Join-Path $OutputRoot ".openwyd-server-build-root.json"
if ($RestoreBaseline) {
    Assert-Directory $OutputRoot "server build output"
    Assert-File $sentinelPath "server build safety sentinel"
    $sentinel = Get-Content -LiteralPath $sentinelPath -Raw | ConvertFrom-Json
    if ($sentinel.schema -ne "openwyd-server-source-build-root-v1" -or
        -not ([string]$sentinel.outputRoot).Equals($OutputRoot, [StringComparison]::OrdinalIgnoreCase)) {
        throw "Output safety sentinel does not own this exact directory: $sentinelPath"
    }

    Assert-ServerStopped
    $runtimeStateRoot = Join-Path $OutputRoot "runtime\Server\DBSrv\run"
    $snapshotStateRoot = Join-Path $OutputRoot "snapshots\baseline\DBSrv\run"
    Assert-Directory $runtimeStateRoot "DBSrv runtime"
    Assert-Directory $snapshotStateRoot "baseline snapshot"

    $backupRoot = Join-Path $OutputRoot (
        "restore-backups\" +
        [DateTime]::UtcNow.ToString("yyyyMMddTHHmmssfffZ") +
        "-" +
        [Guid]::NewGuid().ToString("N")
    )
    New-Item -ItemType Directory -Force -Path $backupRoot | Out-Null
    foreach ($stateName in @("account", "char", "capsule")) {
        $current = Join-Path $runtimeStateRoot $stateName
        $baseline = Join-Path $snapshotStateRoot $stateName
        Assert-Directory $baseline "baseline $stateName directory"
        if (Test-Path -LiteralPath $current) {
            Move-Item -LiteralPath $current -Destination (Join-Path $backupRoot $stateName)
        }
        Copy-Item -LiteralPath $baseline -Destination $current -Recurse
    }

    $restoreReport = [ordered]@{
        schemaVersion = 1
        restoredUtc = [DateTime]::UtcNow.ToString("o")
        outputRoot = $OutputRoot
        snapshot = $snapshotStateRoot
        previousStateBackup = $backupRoot
        restoredDirectories = @("account", "char", "capsule")
        restoredFiles = Get-FileInventory $runtimeStateRoot |
            Where-Object { $_.path -match "^(account|char|capsule)\\" }
    }
    $restoreReportPath = Join-Path $OutputRoot "manifests\last-restore.json"
    Write-JsonFile $restoreReportPath $restoreReport
    Write-Host "Baseline restored. Previous state backup: $backupRoot"
    return
}

if ([string]::IsNullOrWhiteSpace($ServerSourceRoot)) {
    $ServerSourceRoot = Join-Path $artifactsRoot "server-stack\input"
}
$ServerSourceRoot = Get-FullPath $ServerSourceRoot $RepoRoot
Assert-NotFileSystemRoot $ServerSourceRoot "server source root"
if ($ServerSourceRoot.Equals($RepoRoot, [StringComparison]::OrdinalIgnoreCase)) {
    throw "Refusing the repository root as ServerSourceRoot."
}
if ((Test-PathWithin $ServerSourceRoot $RepoRoot) -and
    -not (Test-PathWithin $ServerSourceRoot $artifactsRoot)) {
    throw "ServerSourceRoot inside the repository must be below ignored artifacts/: $ServerSourceRoot"
}

$bundleSourceCandidate = Join-Path $ServerSourceRoot "Source"
$directSourceCandidate = $ServerSourceRoot
if (Test-Path -LiteralPath (Join-Path $bundleSourceCandidate "Code\DBSrv\DBSrv.vcxproj") -PathType Leaf) {
    $resolvedSourceRoot = Get-FullPath $bundleSourceCandidate
    if ([string]::IsNullOrWhiteSpace($RuntimeDataRoot)) {
        $RuntimeDataRoot = Join-Path $ServerSourceRoot "Server"
    }
}
elseif (Test-Path -LiteralPath (Join-Path $directSourceCandidate "Code\DBSrv\DBSrv.vcxproj") -PathType Leaf) {
    $resolvedSourceRoot = Get-FullPath $directSourceCandidate
    if ([string]::IsNullOrWhiteSpace($RuntimeDataRoot)) {
        $RuntimeDataRoot = Join-Path (Split-Path -Parent $resolvedSourceRoot) "Server"
    }
}
else {
    throw "ServerSourceRoot does not contain Source\Code or Code with DBSrv.vcxproj: $ServerSourceRoot"
}

$RuntimeDataRoot = Get-FullPath $RuntimeDataRoot $RepoRoot
$useProvidedStateSnapshot = -not [string]::IsNullOrWhiteSpace($StateSnapshotRoot)
if ($SynchronizeTestAccounts -and -not $useProvidedStateSnapshot) {
    throw "SynchronizeTestAccounts requires StateSnapshotRoot."
}
if ($PrepareFieldFixture -and -not $SynchronizeTestAccounts) {
    throw "PrepareFieldFixture requires SynchronizeTestAccounts."
}
if ($useProvidedStateSnapshot) {
    $StateSnapshotRoot = Get-FullPath $StateSnapshotRoot $RepoRoot
    Assert-NotFileSystemRoot $StateSnapshotRoot "state snapshot root"
    Assert-Directory $StateSnapshotRoot "state snapshot root"
}
Assert-NotFileSystemRoot $resolvedSourceRoot "resolved source root"
Assert-NotFileSystemRoot $RuntimeDataRoot "runtime data root"
if ($resolvedSourceRoot.Equals($RepoRoot, [StringComparison]::OrdinalIgnoreCase) -or
    $RuntimeDataRoot.Equals($RepoRoot, [StringComparison]::OrdinalIgnoreCase)) {
    throw "Refusing the repository root as a source or runtime data root."
}
if ((Test-PathWithin $RuntimeDataRoot $RepoRoot) -and
    -not (Test-PathWithin $RuntimeDataRoot $artifactsRoot) -and
    -not $RuntimeDataRoot.Equals((Join-Path $RepoRoot "Servidor\Server"), [StringComparison]::OrdinalIgnoreCase)) {
    throw "RuntimeDataRoot inside the repository must be tracked Servidor\Server or below ignored artifacts/."
}
if ((Test-PathWithin $OutputRoot $ServerSourceRoot) -or
    (Test-PathWithin $ServerSourceRoot $OutputRoot) -or
    (Test-PathWithin $OutputRoot $resolvedSourceRoot) -or
    (Test-PathWithin $resolvedSourceRoot $OutputRoot) -or
    (Test-PathWithin $OutputRoot $RuntimeDataRoot) -or
    (Test-PathWithin $RuntimeDataRoot $OutputRoot)) {
    throw "OutputRoot must not overlap ServerSourceRoot or RuntimeDataRoot."
}
if ($useProvidedStateSnapshot) {
    if ($StateSnapshotRoot.Equals($RepoRoot, [StringComparison]::OrdinalIgnoreCase)) {
        throw "Refusing the repository root as StateSnapshotRoot."
    }
    if ((Test-PathWithin $StateSnapshotRoot $RepoRoot) -and
        -not (Test-PathWithin $StateSnapshotRoot $artifactsRoot)) {
        throw "StateSnapshotRoot inside the repository must be below ignored artifacts/."
    }
    if ((Test-PathWithin $OutputRoot $StateSnapshotRoot) -or
        (Test-PathWithin $StateSnapshotRoot $OutputRoot) -or
        (Test-PathWithin $StateSnapshotRoot $resolvedSourceRoot) -or
        (Test-PathWithin $resolvedSourceRoot $StateSnapshotRoot) -or
        (Test-PathWithin $StateSnapshotRoot $RuntimeDataRoot) -or
        (Test-PathWithin $RuntimeDataRoot $StateSnapshotRoot)) {
        throw "StateSnapshotRoot must not overlap source, runtime data, or OutputRoot."
    }
}

$sourceCodeRoot = Join-Path $resolvedSourceRoot "Code"
Assert-File (Join-Path $sourceCodeRoot "DBSrv\DBSrv.vcxproj") "DBSrv vcxproj"
Assert-File (Join-Path $sourceCodeRoot "TMSrv\TMSrv.vcxproj") "TMSrv vcxproj"
foreach ($requiredRuntimeDirectory in @("Common", "DBSrv\run", "TMSrv\run")) {
    Assert-Directory (Join-Path $RuntimeDataRoot $requiredRuntimeDirectory) "runtime data directory"
}

Assert-NoReparsePoints $sourceCodeRoot "server source"
Assert-NoReparsePoints $RuntimeDataRoot "runtime data"
if ($useProvidedStateSnapshot) {
    Assert-NoReparsePoints $StateSnapshotRoot "state snapshot"
}

foreach ($accountName in @($TestAccountOne, $TestAccountTwo)) {
    if ($accountName.Length -lt 2 -or $accountName.Length -ge 16 -or
        $accountName -notmatch "^[A-Za-z][A-Za-z0-9]+$") {
        throw "Test account names must be 2-15 ASCII alphanumeric characters beginning with a letter."
    }
}
if ($TestAccountOne.Equals($TestAccountTwo, [StringComparison]::OrdinalIgnoreCase)) {
    throw "The two test account names must be distinct."
}
if ($TestAccountPassword.Length -lt 1 -or $TestAccountPassword.Length -ge 12 -or
    $TestAccountPassword -notmatch "^[!-~]+$") {
    throw "TestAccountPassword must be 1-11 printable ASCII characters and must not be a real credential."
}
$TestAccountOne = $TestAccountOne.ToUpperInvariant()
$TestAccountTwo = $TestAccountTwo.ToUpperInvariant()
$providedStateSnapshotInventory = @()
if ($useProvidedStateSnapshot) {
    $providedStateSnapshotInventory = @(
        Get-ValidatedStateSnapshotInventory `
            -Root $StateSnapshotRoot `
            -Accounts @($TestAccountOne, $TestAccountTwo)
    )
}

if ($ValidateOnly) {
    [ordered]@{
        validation = "succeeded"
        serverSourceRoot = $ServerSourceRoot
        resolvedSourceRoot = $resolvedSourceRoot
        runtimeDataRoot = $RuntimeDataRoot
        stateSnapshotRoot = if ($useProvidedStateSnapshot) { $StateSnapshotRoot } else { $null }
        stateSnapshotFileCount = $providedStateSnapshotInventory.Count
        synchronizeTestAccounts = [bool]$SynchronizeTestAccounts
        outputRoot = $OutputRoot
    } | ConvertTo-Json
    return
}

$reuseExistingOutput = $false
$previousMetadata = $null
if (Test-Path -LiteralPath $OutputRoot) {
    $existingChildren = @(Get-ChildItem -LiteralPath $OutputRoot -Force)
    if ($existingChildren.Count -ne 0) {
        Assert-File $sentinelPath "server build safety sentinel"
        $existingSentinel = Get-Content -LiteralPath $sentinelPath -Raw | ConvertFrom-Json
        if ($existingSentinel.schema -ne "openwyd-server-source-build-root-v1" -or
            -not ([string]$existingSentinel.outputRoot).Equals($OutputRoot, [StringComparison]::OrdinalIgnoreCase)) {
            throw "Refusing to reuse or clean an output without a matching safety sentinel: $OutputRoot"
        }

        if ($Clean) {
            $rebuildBackupRoot = Join-Path $OutputRoot (
                "rebuild-backups\" +
                [DateTime]::UtcNow.ToString("yyyyMMddTHHmmssfffZ") +
                "-" +
                [Guid]::NewGuid().ToString("N")
            )
            New-Item -ItemType Directory -Force -Path $rebuildBackupRoot | Out-Null
            foreach ($childName in @("work", "build", "runtime", "snapshots", "logs", "manifests")) {
                $childPath = Join-Path $OutputRoot $childName
                if (-not (Test-PathWithin $childPath $OutputRoot)) {
                    throw "Internal output path escaped OutputRoot: $childPath"
                }
                if (Test-Path -LiteralPath $childPath) {
                    Move-Item -LiteralPath $childPath -Destination (Join-Path $rebuildBackupRoot $childName)
                }
            }
        }
        else {
            $previousMetadataPath = Join-Path $OutputRoot "manifests\build-metadata.json"
            Assert-File $previousMetadataPath "previous successful server build metadata"
            $previousMetadata =
                Get-Content -LiteralPath $previousMetadataPath -Raw |
                ConvertFrom-Json
            if ([string]$previousMetadata.status -ne "succeeded") {
                throw "Incremental reuse requires a previously successful build. Use -Clean after inspecting the failed output."
            }
            $reuseExistingOutput = $true
        }
    }
}
else {
    New-Item -ItemType Directory -Path $OutputRoot | Out-Null
}

$workRoot = Join-Path $OutputRoot "work"
$workSourceRoot = Join-Path $workRoot "Source"
$workCodeRoot = Join-Path $workSourceRoot "Code"
$stagedStateRoot = Join-Path $workRoot "provided-state\DBSrv\run"
$buildRoot = Join-Path $OutputRoot "build"
$runtimeServerRoot = Join-Path $OutputRoot "runtime\Server"
$snapshotRoot = Join-Path $OutputRoot "snapshots\baseline\DBSrv\run"
$logsRoot = Join-Path $OutputRoot "logs"
$manifestsRoot = Join-Path $OutputRoot "manifests"
New-Item -ItemType Directory -Force -Path @(
    $workCodeRoot,
    $buildRoot,
    $runtimeServerRoot,
    $snapshotRoot,
    $logsRoot,
    $manifestsRoot
) | Out-Null

if (-not $reuseExistingOutput) {
    $sentinelValue = [ordered]@{
        schema = "openwyd-server-source-build-root-v1"
        outputRoot = $OutputRoot
        createdUtc = [DateTime]::UtcNow.ToString("o")
    }
    Write-JsonFile $sentinelPath $sentinelValue
}

$metadataPath = Join-Path $manifestsRoot "build-metadata.json"
$metadata = [ordered]@{
    schemaVersion = 1
    status = "running"
    startedUtc = [DateTime]::UtcNow.ToString("o")
    completedUtc = $null
    error = $null
    inputs = [ordered]@{
        serverSourceRoot = $ServerSourceRoot
        resolvedSourceRoot = $resolvedSourceRoot
        runtimeDataRoot = $RuntimeDataRoot
        stateSnapshot = $null
    }
    outputRoot = $OutputRoot
    configuration = "Debug"
    platform = "Win32"
    openWydCompare = $true
    projectSelection = $Project
    incrementalReuse = $reuseExistingOutput
    sourceCopy = $null
    sourcePatches = @()
    projects = @()
    runtime = $null
    snapshot = $null
    toolchain = $null
    testAccounts = $null
}
Write-JsonFile $metadataPath $metadata

try {
    if ($useProvidedStateSnapshot -and -not $reuseExistingOutput) {
        New-Item -ItemType Directory -Force -Path $stagedStateRoot | Out-Null
        foreach ($stateName in @("account", "char", "capsule")) {
            $stateSource = Join-Path $StateSnapshotRoot $stateName
            $stateDestination = Join-Path $stagedStateRoot $stateName
            $null = Copy-TreeFiles $stateSource $stateDestination {
                param($file, $relative)
                if (Test-IsPortableExecutable $file.FullName) {
                    throw "Portable executable found while staging supplied flat-file state: $($file.FullName)"
                }
                return [ordered]@{ Include = $true; Reason = ""; Hash = $false }
            }
        }
        $sourceInventoryAfterStaging = @(
            Get-ValidatedStateSnapshotInventory `
                -Root $StateSnapshotRoot `
                -Accounts @($TestAccountOne, $TestAccountTwo)
        )
        Assert-FileInventoriesEqual `
            -Expected $providedStateSnapshotInventory `
            -Actual $sourceInventoryAfterStaging `
            -Description "Supplied state snapshot changed while it was staged"
        $stagedStateInventory = @(Get-FileInventory $stagedStateRoot)
        Assert-FileInventoriesEqual `
            -Expected $providedStateSnapshotInventory `
            -Actual $stagedStateInventory `
            -Description "Staged state snapshot"
        $metadata.inputs.stateSnapshot = [ordered]@{
            sourceRoot = $StateSnapshotRoot
            stagedRoot = $stagedStateRoot
            stagedUtc = [DateTime]::UtcNow.ToString("o")
            stateDirectories = @("account", "char", "capsule")
            fileCount = $stagedStateInventory.Count
            files = $stagedStateInventory
        }
        Write-JsonFile `
            (Join-Path $manifestsRoot "provided-state-input-inventory.json") `
            $metadata.inputs.stateSnapshot
        Write-JsonFile $metadataPath $metadata
    }
    elseif ($reuseExistingOutput -and $null -ne $previousMetadata.inputs.stateSnapshot) {
        $metadata.inputs.stateSnapshot = $previousMetadata.inputs.stateSnapshot
    }

    $sourceAllowedExtensions = @(
        ".cpp",
        ".h",
        ".hpp",
        ".inl",
        ".vcxproj",
        ".filters",
        ".props",
        ".targets"
    )
    $compiledExtensions = @(
        ".exe",
        ".dll",
        ".lib",
        ".obj",
        ".pdb",
        ".ilk",
        ".exp",
        ".map",
        ".sys",
        ".com",
        ".scr"
    )

    $previousSourceFiles = @{}
    if ($reuseExistingOutput -and $null -ne $previousMetadata.sourceCopy) {
        foreach ($entry in @($previousMetadata.sourceCopy.copied)) {
            $previousSourceFiles[([string]$entry.path).ToLowerInvariant()] = $entry
        }
    }
    $sourceCopy = Copy-TreeFiles $sourceCodeRoot $workCodeRoot {
        param($file, $relative)
        $extension = $file.Extension.ToLowerInvariant()
        if ($sourceAllowedExtensions -contains $extension) {
            return [ordered]@{ Include = $true; Reason = ""; Hash = $false }
        }
        $hashExcluded = $compiledExtensions -contains $extension
        return [ordered]@{
            Include = $false
            Reason = if ($hashExcluded) { "compiled artifact excluded" } else { "not in text source allowlist" }
            Hash = $hashExcluded
        }
    } -PreviousFiles $previousSourceFiles
    $metadata.sourceCopy = [ordered]@{
        copiedCount = @($sourceCopy.copied).Count
        excludedCount = @($sourceCopy.excluded).Count
        copied = $sourceCopy.copied
        excluded = $sourceCopy.excluded
    }
    Write-JsonFile (Join-Path $manifestsRoot "source-inventory.json") $metadata.sourceCopy

    $workCompiledFiles = @(
        Get-ChildItem -LiteralPath $workCodeRoot -File -Recurse |
            Where-Object { $compiledExtensions -contains $_.Extension.ToLowerInvariant() }
    )
    if ($workCompiledFiles.Count -ne 0) {
        throw "Compiled file reached the working source copy: $($workCompiledFiles[0].FullName)"
    }

    $metadata.sourcePatches = @(Apply-CompareSourcePatches $workCodeRoot $RepoRoot)
    $projectNames = if ($Project -eq "All") { @("DBSrv", "TMSrv") } else { @($Project) }
    $projectPlans = @{}
    foreach ($projectName in $projectNames) {
        $projectPlans[$projectName] = Get-ProjectCppSources $projectName $workCodeRoot
        $compareSourceRelative = if ($projectName -eq "TMSrv") {
            "TMSrv\OpenWydCompareServer.cpp"
        }
        elseif ($projectName -eq "DBSrv") {
            "DBSrv\OpenWydCompareDbServer.cpp"
        }
        else {
            throw "No compare overlay source is defined for project: $projectName"
        }
        $compareSource = Join-Path $workCodeRoot $compareSourceRelative
        Assert-File $compareSource "generated $projectName compare overlay"
        $projectPlans[$projectName].sources = @(
            @($projectPlans[$projectName].sources) +
            @([ordered]@{
                path = $compareSourceRelative
                fullPath = $compareSource
                sha256 = (Get-FileHash -Algorithm SHA256 -LiteralPath $compareSource).Hash
            })
        )
    }

    if ([string]::IsNullOrWhiteSpace($ToolsRoot)) {
        $ToolsRoot = Join-Path (Split-Path -Parent $RepoRoot) ".tools"
    }
    $ToolsRoot = Get-FullPath $ToolsRoot
    $portableMsvcRoot = Join-Path $ToolsRoot "portable-msvc-v142-x86\msvc"
    $msvcVersionsRoot = Join-Path $portableMsvcRoot "VC\Tools\MSVC"
    $windowsKitRoot = Join-Path $portableMsvcRoot "Windows Kits\10"
    Assert-Directory $msvcVersionsRoot "portable MSVC versions directory"
    Assert-Directory $windowsKitRoot "portable Windows SDK"

    $msvcVersionDirectory = Get-LatestVersionDirectory $msvcVersionsRoot {
        $_.Name.StartsWith("14.29.", [StringComparison]::Ordinal)
    }
    $msvcVersion = $msvcVersionDirectory.Name
    $msvcToolsRoot = $msvcVersionDirectory.FullName
    $sdkVersionDirectory = Get-LatestVersionDirectory (Join-Path $windowsKitRoot "Include") {
        (Test-Path -LiteralPath (Join-Path $_.FullName "shared\sdkddkver.h") -PathType Leaf) -and
        (Test-Path -LiteralPath (Join-Path $windowsKitRoot "Lib\$($_.Name)\um\x86\gdi32.lib") -PathType Leaf)
    }
    $sdkVersion = $sdkVersionDirectory.Name

    $compiler = Join-Path $msvcToolsRoot "bin\Hostx64\x86\cl.exe"
    $linker = Join-Path $msvcToolsRoot "bin\Hostx64\x86\link.exe"
    $dumpbin = Join-Path $msvcToolsRoot "bin\Hostx64\x86\dumpbin.exe"
    Assert-File $compiler "MSVC v142 x86 compiler"
    Assert-File $linker "MSVC v142 x86 linker"
    Assert-File $dumpbin "MSVC dumpbin"

    $msvcInclude = Join-Path $msvcToolsRoot "include"
    $sdkIncludeRoot = Join-Path $windowsKitRoot "Include\$sdkVersion"
    $vcLibraryPath = Join-Path $msvcToolsRoot "lib\x86"
    $sdkUcrtLibraryPath = Join-Path $windowsKitRoot "Lib\$sdkVersion\ucrt\x86"
    $sdkUmLibraryPath = Join-Path $windowsKitRoot "Lib\$sdkVersion\um\x86"
    $compilerBin = Split-Path -Parent $compiler
    $sdkBin = Join-Path $windowsKitRoot "bin\$sdkVersion\x64"
    foreach ($requiredDirectory in @(
        $msvcInclude,
        $sdkIncludeRoot,
        $vcLibraryPath,
        $sdkUcrtLibraryPath,
        $sdkUmLibraryPath,
        $compilerBin,
        $sdkBin
    )) {
        Assert-Directory $requiredDirectory "required toolchain directory"
    }

    $metadata.toolchain = [ordered]@{
        compiler = $compiler
        compilerVersion = (Get-Item -LiteralPath $compiler).VersionInfo.FileVersion
        compilerSha256 = (Get-FileHash -Algorithm SHA256 -LiteralPath $compiler).Hash
        linker = $linker
        linkerVersion = (Get-Item -LiteralPath $linker).VersionInfo.FileVersion
        linkerSha256 = (Get-FileHash -Algorithm SHA256 -LiteralPath $linker).Hash
        dumpbin = $dumpbin
        msvcVersion = $msvcVersion
        windowsSdkVersion = $sdkVersion
        recoveredLibrariesUsed = @()
    }

    $environmentKeys = @("PATH", "INCLUDE", "LIB")
    $savedEnvironment = @{}
    foreach ($key in $environmentKeys) {
        $savedEnvironment[$key] = [Environment]::GetEnvironmentVariable($key, "Process")
    }

    $builtProjects = New-Object Collections.Generic.List[object]
    $accountProvisioner = $null
    try {
        $includePath = @(
            $msvcInclude,
            (Join-Path $sdkIncludeRoot "ucrt"),
            (Join-Path $sdkIncludeRoot "shared"),
            (Join-Path $sdkIncludeRoot "um"),
            (Join-Path $sdkIncludeRoot "winrt"),
            (Join-Path $sdkIncludeRoot "cppwinrt")
        ) -join ";"
        $libraryPath = @($vcLibraryPath, $sdkUcrtLibraryPath, $sdkUmLibraryPath) -join ";"
        [Environment]::SetEnvironmentVariable(
            "PATH",
            $compilerBin + ";" + $sdkBin + ";" + $savedEnvironment["PATH"],
            "Process"
        )
        [Environment]::SetEnvironmentVariable("INCLUDE", $includePath, "Process")
        [Environment]::SetEnvironmentVariable("LIB", $libraryPath, "Process")

        $systemLibraries = @(
            "winmm.lib",
            "ws2_32.lib",
            "kernel32.lib",
            "user32.lib",
            "gdi32.lib"
        )
        $allowedDependencies = @(
            "winmm.dll",
            "ws2_32.dll",
            "kernel32.dll",
            "user32.dll",
            "gdi32.dll"
        )

        foreach ($projectName in $projectNames) {
            $plan = $projectPlans[$projectName]
            $projectBuildRoot = Join-Path $buildRoot $projectName
            $objectRoot = Join-Path $projectBuildRoot "obj"
            New-Item -ItemType Directory -Force -Path $projectBuildRoot, $objectRoot | Out-Null
            $objectFiles = @(
                $plan.sources | ForEach-Object {
                    Join-Path $objectRoot "$([IO.Path]::GetFileNameWithoutExtension($_.path)).obj"
                }
            )
            $headerFiles = @(
                Get-ChildItem -LiteralPath $workCodeRoot -File -Recurse |
                    Where-Object {
                        $_.Extension.ToLowerInvariant() -in @(
                            ".h", ".hpp", ".inl", ".vcxproj", ".props", ".targets"
                        )
                    }
            )
            $latestHeaderWriteUtc = if ($headerFiles.Count -eq 0) {
                [DateTime]::MinValue
            }
            else {
                ($headerFiles |
                    Sort-Object LastWriteTimeUtc -Descending |
                    Select-Object -First 1).LastWriteTimeUtc
            }
            $staleSources = New-Object Collections.Generic.List[object]
            for ($sourceIndex = 0; $sourceIndex -lt @($plan.sources).Count; ++$sourceIndex) {
                $source = $plan.sources[$sourceIndex]
                $objectFile = $objectFiles[$sourceIndex]
                if (-not (Test-Path -LiteralPath $objectFile -PathType Leaf)) {
                    $staleSources.Add($source)
                    continue
                }
                $objectWriteUtc = (Get-Item -LiteralPath $objectFile).LastWriteTimeUtc
                if (
                    (Get-Item -LiteralPath $source.fullPath).LastWriteTimeUtc -gt
                        $objectWriteUtc -or
                    $latestHeaderWriteUtc -gt $objectWriteUtc
                ) {
                    $staleSources.Add($source)
                }
            }

            $compileArguments = @(
                "/nologo",
                "/EHsc",
                "/W0",
                "/Od",
                "/Zi",
                "/MTd",
                "/Gy",
                "/FS",
                "/MP",
                "/c",
                "/D_CRT_SECURE_NO_WARNINGS",
                "/D_PACKET_DEBUG",
                "/DOPENWYD_COMPARE=1",
                "/DWIN32",
                "/D_WINDOWS",
                "/D_DEBUG",
                "/I`"$workCodeRoot`"",
                "/I`"$(Join-Path $workCodeRoot 'jsonlib')`"",
                "/Fo$objectRoot\",
                "/Fd`"$(Join-Path $projectBuildRoot "$projectName-compile.pdb")`""
            )
            $compileArguments += @($staleSources | ForEach-Object { "`"$($_.fullPath)`"" })
            $compileResponse = Join-Path $projectBuildRoot "$projectName-cl.rsp"
            [IO.File]::WriteAllLines($compileResponse, $compileArguments, [Text.Encoding]::Unicode)
            $compileLog = Join-Path $logsRoot "$projectName-compile.log"

            $savedPreference = $ErrorActionPreference
            if ($staleSources.Count -ne 0) {
                Write-Host (
                    "Compiling ${projectName}: $($staleSources.Count) stale of " +
                    "$(@($plan.sources).Count) .cpp files"
                )
                $ErrorActionPreference = "Continue"
                & $compiler "@$compileResponse" 2>&1 |
                    Tee-Object -FilePath $compileLog
                $compileExitCode = $LASTEXITCODE
                $ErrorActionPreference = $savedPreference
                if ($compileExitCode -ne 0) {
                    throw "$projectName compilation failed with exit code $compileExitCode. See $compileLog"
                }
            }
            else {
                "Up to date; no C++ compilation required." |
                    Set-Content -LiteralPath $compileLog -Encoding UTF8
                Write-Host "$projectName objects are up to date"
            }

            $missingObjects = @($objectFiles | Where-Object { -not (Test-Path -LiteralPath $_ -PathType Leaf) })
            if ($missingObjects.Count -ne 0) {
                throw "$projectName did not produce all expected objects: $($missingObjects -join ', ')"
            }

            $outputExe = Join-Path $projectBuildRoot "$projectName.exe"
            $linkArguments = @(
                "/NOLOGO",
                "/DEBUG",
                "/INCREMENTAL",
                "/VERBOSE:LIB",
                "/SUBSYSTEM:WINDOWS",
                "/MACHINE:X86",
                "/OUT:`"$outputExe`"",
                "/PDB:`"$(Join-Path $projectBuildRoot "$projectName.pdb")`""
            )
            $linkArguments += @($objectFiles | ForEach-Object { "`"$_`"" })
            $linkArguments += $systemLibraries
            $linkResponse = Join-Path $projectBuildRoot "$projectName-link.rsp"
            [IO.File]::WriteAllLines($linkResponse, $linkArguments, [Text.Encoding]::Unicode)
            $linkLog = Join-Path $logsRoot "$projectName-link.log"

            $linkRequired = -not (
                Test-Path -LiteralPath $outputExe -PathType Leaf
            )
            if (-not $linkRequired) {
                $outputWriteUtc = (Get-Item -LiteralPath $outputExe).LastWriteTimeUtc
                $linkRequired = @(
                    $objectFiles |
                        Where-Object {
                            (Get-Item -LiteralPath $_).LastWriteTimeUtc -gt
                                $outputWriteUtc
                        }
                ).Count -ne 0
            }
            if ($linkRequired) {
                Write-Host "Linking $projectName without recovered libraries"
                $ErrorActionPreference = "Continue"
                $linkOutput = @(& $linker "@$linkResponse" 2>&1)
                $linkExitCode = $LASTEXITCODE
                $ErrorActionPreference = $savedPreference
                $linkOutput | Set-Content -LiteralPath $linkLog -Encoding UTF8
                if ($linkExitCode -ne 0) {
                    throw "$projectName link failed with exit code $linkExitCode. See $linkLog"
                }
            }
            else {
                Write-Host "$projectName executable is up to date"
            }
            $recoveredLibraryEvidence = if ($linkRequired) {
                @(
                    Get-Content -LiteralPath $linkLog |
                        Where-Object {
                            $_ -match [Text.RegularExpressions.Regex]::Escape($resolvedSourceRoot) -and
                            $_ -match "\.(lib|dll)(\s|$)"
                        }
                )
            }
            else {
                @()
            }
            if ($recoveredLibraryEvidence.Count -ne 0) {
                throw "$projectName linker log references a recovered library: $($recoveredLibraryEvidence[0])"
            }

            $machine = Get-PeMachine $outputExe
            if ($machine -ne 0x014C) {
                throw ("Expected PE32 x86 machine 0x014C, got 0x{0:X4}: {1}" -f $machine, $outputExe)
            }

            $dependencyLog = Join-Path $logsRoot "$projectName-dependents.log"
            $dependencyLines = @(& $dumpbin /nologo /dependents $outputExe 2>&1)
            $dependencyLines | Set-Content -LiteralPath $dependencyLog -Encoding UTF8
            if ($LASTEXITCODE -ne 0) {
                throw "dumpbin failed for $outputExe. See $dependencyLog"
            }
            $dependencies = @(
                $dependencyLines |
                    ForEach-Object {
                        if ([string]$_ -match "^\s+([A-Za-z0-9_.-]+\.dll)\s*$") {
                            $Matches[1].ToLowerInvariant()
                        }
                    } |
                    Sort-Object -Unique
            )
            $unexpectedDependencies = @(
                $dependencies | Where-Object { $allowedDependencies -notcontains $_ }
            )
            if ($unexpectedDependencies.Count -ne 0) {
                throw "$projectName imports an unexpected runtime DLL: $($unexpectedDependencies -join ', ')"
            }

            $outputFile = Get-Item -LiteralPath $outputExe
            $builtProjects.Add([ordered]@{
                name = $projectName
                projectFile = Get-RelativePath $workCodeRoot $plan.project
                compiledSourceCount = @($plan.sources).Count
                recompiledSourceCount = $staleSources.Count
                linked = $linkRequired
                compiledSources = @(
                    $plan.sources | ForEach-Object {
                        [ordered]@{ path = $_.path; sha256 = $_.sha256 }
                    }
                )
                excludedProjectEntries = $plan.excluded
                excludedResources = $plan.excludedResources
                executable = $outputExe
                size = $outputFile.Length
                sha256 = (Get-FileHash -Algorithm SHA256 -LiteralPath $outputExe).Hash
                peMachine = ("0x{0:X4}" -f $machine)
                objectCount = $objectFiles.Count
                linkedLibraries = $systemLibraries
                dependencies = $dependencies
                compileResponse = $compileResponse
                linkResponse = $linkResponse
                compileLog = $compileLog
                linkLog = $linkLog
                dependencyLog = $dependencyLog
            })
        }

        $provisionerBuildRoot = Join-Path $buildRoot "account-provisioner"
        $provisionerObjectRoot = Join-Path $provisionerBuildRoot "obj"
        $provisionerSource = Join-Path $workRoot "provision_compare_accounts.cpp"
        $officialPrimitivesSource = Join-Path $workRoot "official_account_primitives.cpp"
        New-Item -ItemType Directory -Force -Path $provisionerBuildRoot, $provisionerObjectRoot | Out-Null
        Write-AccountProvisionerSource $provisionerSource
        $provisionerExtraction = Write-OfficialAccountPrimitivesSource `
            $workCodeRoot `
            $officialPrimitivesSource
        $provisionerSources = @(
            $officialPrimitivesSource,
            $provisionerSource
        )
        foreach ($provisionerInput in $provisionerSources) {
            Assert-File $provisionerInput "account provisioner source"
        }
        $provisionerObjects = @(
            (Join-Path $provisionerObjectRoot "official_account_primitives.obj"),
            (Join-Path $provisionerObjectRoot "provision_compare_accounts.obj")
        )
        $staleProvisionerSources = New-Object Collections.Generic.List[string]
        for (
            $provisionerIndex = 0;
            $provisionerIndex -lt $provisionerSources.Count;
            ++$provisionerIndex
        ) {
            $provisionerInput = $provisionerSources[$provisionerIndex]
            $provisionerObject = $provisionerObjects[$provisionerIndex]
            if (
                -not (Test-Path -LiteralPath $provisionerObject -PathType Leaf) -or
                (Get-Item -LiteralPath $provisionerInput).LastWriteTimeUtc -gt
                    (Get-Item -LiteralPath $provisionerObject).LastWriteTimeUtc -or
                $latestHeaderWriteUtc -gt
                    (Get-Item -LiteralPath $provisionerObject).LastWriteTimeUtc
            ) {
                $staleProvisionerSources.Add($provisionerInput)
            }
        }

        $provisionerCompileArguments = @(
            "/nologo",
            "/EHsc",
            "/W0",
            "/Od",
            "/Zi",
            "/MTd",
            "/Gy",
            "/FS",
            "/c",
            "/D_CRT_SECURE_NO_WARNINGS",
            "/DOPENWYD_COMPARE=1",
            "/DWIN32",
            "/D_WINDOWS",
            "/D_DEBUG",
            "/I`"$workCodeRoot`"",
            "/I`"$(Join-Path $workCodeRoot 'jsonlib')`"",
            "/Fo$provisionerObjectRoot\",
            "/Fd`"$(Join-Path $provisionerBuildRoot 'account-provisioner-compile.pdb')`""
        )
        $provisionerCompileArguments += @(
            $staleProvisionerSources | ForEach-Object { "`"$_`"" }
        )
        $provisionerCompileResponse = Join-Path $provisionerBuildRoot "account-provisioner-cl.rsp"
        [IO.File]::WriteAllLines(
            $provisionerCompileResponse,
            $provisionerCompileArguments,
            [Text.Encoding]::Unicode
        )
        $provisionerCompileLog = Join-Path $logsRoot "account-provisioner-compile.log"
        $savedPreference = $ErrorActionPreference
        if ($staleProvisionerSources.Count -ne 0) {
            Write-Host (
                "Compiling local account provisioner: " +
                "$($staleProvisionerSources.Count) stale source(s)"
            )
            $ErrorActionPreference = "Continue"
            & $compiler "@$provisionerCompileResponse" 2>&1 |
                Tee-Object -FilePath $provisionerCompileLog
            $provisionerCompileExitCode = $LASTEXITCODE
            $ErrorActionPreference = $savedPreference
            if ($provisionerCompileExitCode -ne 0) {
                throw "Account provisioner compilation failed with exit code $provisionerCompileExitCode. See $provisionerCompileLog"
            }
        }
        else {
            "Up to date; no C++ compilation required." |
                Set-Content -LiteralPath $provisionerCompileLog -Encoding UTF8
            Write-Host "Account provisioner objects are up to date"
        }

        foreach ($provisionerObject in $provisionerObjects) {
            Assert-File $provisionerObject "account provisioner object"
        }
        $provisionerExe = Join-Path $provisionerBuildRoot "provision_compare_accounts.exe"
        $provisionerLinkArguments = @(
            "/NOLOGO",
            "/DEBUG",
            "/INCREMENTAL",
            "/OPT:REF",
            "/VERBOSE:LIB",
            "/SUBSYSTEM:CONSOLE",
            "/MACHINE:X86",
            "/OUT:`"$provisionerExe`"",
            "/PDB:`"$(Join-Path $provisionerBuildRoot 'account-provisioner.pdb')`""
        )
        $provisionerLinkArguments += @($provisionerObjects | ForEach-Object { "`"$_`"" })
        $provisionerLinkArguments += $systemLibraries
        $provisionerLinkResponse = Join-Path $provisionerBuildRoot "account-provisioner-link.rsp"
        [IO.File]::WriteAllLines(
            $provisionerLinkResponse,
            $provisionerLinkArguments,
            [Text.Encoding]::Unicode
        )
        $provisionerLinkLog = Join-Path $logsRoot "account-provisioner-link.log"
        $provisionerLinkRequired = -not (
            Test-Path -LiteralPath $provisionerExe -PathType Leaf
        )
        if (-not $provisionerLinkRequired) {
            $provisionerOutputWriteUtc = (
                Get-Item -LiteralPath $provisionerExe
            ).LastWriteTimeUtc
            $provisionerLinkRequired = @(
                $provisionerObjects |
                    Where-Object {
                        (Get-Item -LiteralPath $_).LastWriteTimeUtc -gt
                            $provisionerOutputWriteUtc
                    }
            ).Count -ne 0
        }
        if ($provisionerLinkRequired) {
            $ErrorActionPreference = "Continue"
            $provisionerLinkOutput = @(
                & $linker "@$provisionerLinkResponse" 2>&1
            )
            $provisionerLinkExitCode = $LASTEXITCODE
            $ErrorActionPreference = $savedPreference
            $provisionerLinkOutput |
                Set-Content -LiteralPath $provisionerLinkLog -Encoding UTF8
            if ($provisionerLinkExitCode -ne 0) {
                throw "Account provisioner link failed with exit code $provisionerLinkExitCode. See $provisionerLinkLog"
            }
        }
        else {
            Write-Host "Account provisioner executable is up to date"
        }
        $provisionerRecoveredLibraries = if ($provisionerLinkRequired) {
            @(
                Get-Content -LiteralPath $provisionerLinkLog |
                    Where-Object {
                        $_ -match [Text.RegularExpressions.Regex]::Escape($resolvedSourceRoot) -and
                        $_ -match "\.(lib|dll)(\s|$)"
                    }
            )
        }
        else {
            @()
        }
        if ($provisionerRecoveredLibraries.Count -ne 0) {
            throw "Account provisioner references a recovered library: $($provisionerRecoveredLibraries[0])"
        }
        $provisionerMachine = Get-PeMachine $provisionerExe
        if ($provisionerMachine -ne 0x014C) {
            throw "Account provisioner is not PE32 x86: $provisionerExe"
        }
        $provisionerDependencyLog = Join-Path $logsRoot "account-provisioner-dependents.log"
        $provisionerDependencyLines = @(& $dumpbin /nologo /dependents $provisionerExe 2>&1)
        $provisionerDependencyLines | Set-Content -LiteralPath $provisionerDependencyLog -Encoding UTF8
        if ($LASTEXITCODE -ne 0) {
            throw "dumpbin failed for the account provisioner. See $provisionerDependencyLog"
        }
        $provisionerDependencies = @(
            $provisionerDependencyLines |
                ForEach-Object {
                    if ([string]$_ -match "^\s+([A-Za-z0-9_.-]+\.dll)\s*$") {
                        $Matches[1].ToLowerInvariant()
                    }
                } |
                Sort-Object -Unique
        )
        $provisionerUnexpectedDependencies = @(
            $provisionerDependencies | Where-Object { $allowedDependencies -notcontains $_ }
        )
        if ($provisionerUnexpectedDependencies.Count -ne 0) {
            throw "Account provisioner imports an unexpected runtime DLL: $($provisionerUnexpectedDependencies -join ', ')"
        }
        $accountProvisioner = [ordered]@{
            executable = $provisionerExe
            size = (Get-Item -LiteralPath $provisionerExe).Length
            sha256 = (Get-FileHash -Algorithm SHA256 -LiteralPath $provisionerExe).Hash
            recompiledSourceCount = $staleProvisionerSources.Count
            linked = $provisionerLinkRequired
            peMachine = ("0x{0:X4}" -f $provisionerMachine)
            officialSources = $provisionerExtraction.originalSources
            generatedSources = @(
                @($officialPrimitivesSource, $provisionerSource) | ForEach-Object {
                    [ordered]@{
                        path = Get-RelativePath $workRoot $_
                        sha256 = (Get-FileHash -Algorithm SHA256 -LiteralPath $_).Hash
                    }
                }
            )
            linkedLibraries = $systemLibraries
            dependencies = $provisionerDependencies
            compileResponse = $provisionerCompileResponse
            linkResponse = $provisionerLinkResponse
            compileLog = $provisionerCompileLog
            linkLog = $provisionerLinkLog
            dependencyLog = $provisionerDependencyLog
        }
    }
    finally {
        foreach ($key in $environmentKeys) {
            [Environment]::SetEnvironmentVariable($key, $savedEnvironment[$key], "Process")
        }
    }
    $effectiveProjects = New-Object Collections.Generic.List[object]
    foreach ($builtProject in $builtProjects) {
        $effectiveProjects.Add($builtProject)
    }
    if ($reuseExistingOutput) {
        foreach ($previousProject in @($previousMetadata.projects)) {
            if (
                @($builtProjects |
                    Where-Object {
                        ([string]$_.name).Equals(
                            [string]$previousProject.name,
                            [StringComparison]::OrdinalIgnoreCase
                        )
                    }).Count -eq 0
            ) {
                $effectiveProjects.Add($previousProject)
            }
        }
    }
    $metadata.projects = $effectiveProjects.ToArray()

    $runtimeCompiledExtensions = @(
        ".exe",
        ".dll",
        ".lib",
        ".obj",
        ".pdb",
        ".ilk",
        ".exp",
        ".map",
        ".sys",
        ".com",
        ".scr"
    )
    $runtimeCopy = [ordered]@{
        copied = New-Object Collections.Generic.List[object]
        excluded = New-Object Collections.Generic.List[object]
    }
    if (-not $reuseExistingOutput) {
        foreach ($runtimePart in @("Common", "DBSrv\run", "TMSrv\run")) {
            $partSource = Join-Path $RuntimeDataRoot $runtimePart
            $partDestination = Join-Path $runtimeServerRoot $runtimePart
            $partResult = Copy-TreeFiles $partSource $partDestination {
                param($file, $relative)
                if ($useProvidedStateSnapshot -and
                    $runtimePart -eq "DBSrv\run" -and
                    $relative -match "^(account|char|capsule)(\\|$)") {
                    return [ordered]@{
                        Include = $false
                        Reason = "flat-file state replaced by supplied snapshot"
                        Hash = $true
                    }
                }
                $extension = $file.Extension.ToLowerInvariant()
                if ($runtimeCompiledExtensions -contains $extension) {
                    return [ordered]@{
                        Include = $false
                        Reason = "precompiled runtime artifact excluded"
                        Hash = $true
                    }
                }
                if (Test-IsPortableExecutable $file.FullName) {
                    return [ordered]@{
                        Include = $false
                        Reason = "MZ/PE payload excluded regardless of extension"
                        Hash = $true
                    }
                }
                return [ordered]@{ Include = $true; Reason = ""; Hash = $false }
            }
            foreach ($entry in $partResult.copied) {
                $entry.path = Join-Path $runtimePart $entry.path
                $runtimeCopy.copied.Add($entry)
            }
            foreach ($entry in $partResult.excluded) {
                $entry.path = Join-Path $runtimePart $entry.path
                $runtimeCopy.excluded.Add($entry)
            }
        }
    }

    $providedStateImport = $null
    if ($useProvidedStateSnapshot -and -not $reuseExistingOutput) {
        $dbRunDirectory = Join-Path $runtimeServerRoot "DBSrv\run"
        foreach ($stateName in @("account", "char", "capsule")) {
            $stateSource = Join-Path $stagedStateRoot $stateName
            $stateDestination = Join-Path $dbRunDirectory $stateName
            $null = Copy-TreeFiles $stateSource $stateDestination {
                param($file, $relative)
                if (Test-IsPortableExecutable $file.FullName) {
                    throw "Portable executable found in staged flat-file state: $($file.FullName)"
                }
                return [ordered]@{ Include = $true; Reason = ""; Hash = $false }
            }
        }
        $runtimeStateInventory = @(
            Get-FileInventory $dbRunDirectory |
                Where-Object { $_.path -match "^(account|char|capsule)\\" }
        )
        Assert-FileInventoriesEqual `
            -Expected $providedStateSnapshotInventory `
            -Actual $runtimeStateInventory `
            -Description "Imported runtime state"
        $providedStateImport = [ordered]@{
            mode = "provided-snapshot"
            stagedRoot = $stagedStateRoot
            destinationRoot = $dbRunDirectory
            fileCount = $runtimeStateInventory.Count
            files = $runtimeStateInventory
        }
    }

    $compareLogDirectories = [ordered]@{
        dbsrv = Join-Path $runtimeServerRoot "DBSrv\run\Log"
        tmsrv = Join-Path $runtimeServerRoot "TMSrv\run\Log"
    }
    foreach ($compareLogDirectory in $compareLogDirectories.Values) {
        New-Item -ItemType Directory -Force -Path $compareLogDirectory | Out-Null
        Assert-Directory $compareLogDirectory "persistent OPENWYD_COMPARE log directory"
    }

    $loopbackResults = @(Set-RuntimeLoopbackConfiguration $runtimeServerRoot)
    foreach ($builtProject in $builtProjects) {
        $runDirectory = Join-Path $runtimeServerRoot "$($builtProject.name)\run"
        Assert-Directory $runDirectory "$($builtProject.name) runtime directory"
        $runtimeExe = Join-Path $runDirectory "$($builtProject.name).exe"
        Copy-Item -LiteralPath $builtProject.executable -Destination $runtimeExe -Force
        $runtimeHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $runtimeExe).Hash
        if (-not $runtimeHash.Equals($builtProject.sha256, [StringComparison]::OrdinalIgnoreCase)) {
            throw "Runtime copy hash mismatch: $runtimeExe"
        }
        $builtProject.runtimeExecutable = $runtimeExe
    }

    $runtimeExecutables = @(Get-ChildItem -LiteralPath $runtimeServerRoot -File -Filter "*.exe" -Recurse)
    if ($runtimeExecutables.Count -ne $effectiveProjects.Count) {
        throw "Runtime contains an unexpected executable count: $($runtimeExecutables.Count)"
    }
    foreach ($runtimeExecutable in $runtimeExecutables) {
        $matchingBuild = @(
            $effectiveProjects |
                Where-Object {
                    [IO.Path]::GetFileName($_.executable).Equals(
                        $runtimeExecutable.Name,
                        [StringComparison]::OrdinalIgnoreCase
                    )
                }
        )
        if ($matchingBuild.Count -ne 1) {
            throw "Runtime executable did not come from this build: $($runtimeExecutable.FullName)"
        }
        $runtimeHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $runtimeExecutable.FullName).Hash
        if (-not $runtimeHash.Equals($matchingBuild[0].sha256, [StringComparison]::OrdinalIgnoreCase)) {
            throw "Runtime executable differs from this build: $($runtimeExecutable.FullName)"
        }
    }

    $runtimeCompiledResidue = @(
        Get-ChildItem -LiteralPath $runtimeServerRoot -File -Recurse |
            Where-Object {
                $_.Extension -ne ".exe" -and
                $runtimeCompiledExtensions -contains $_.Extension.ToLowerInvariant()
            }
    )
    if ($runtimeCompiledResidue.Count -ne 0) {
        throw "Precompiled residue reached runtime: $($runtimeCompiledResidue[0].FullName)"
    }

    $dbRunDirectory = Join-Path $runtimeServerRoot "DBSrv\run"
    if ($reuseExistingOutput) {
        if ($null -eq $previousMetadata.testAccounts) {
            throw "Previous build metadata does not describe the runtime test accounts. Use -Clean."
        }
        $previousAccountNames = @(
            $previousMetadata.testAccounts.accounts |
                ForEach-Object { ([string]$_.account).ToUpperInvariant() }
        )
        foreach ($accountName in @($TestAccountOne, $TestAccountTwo)) {
            if ($previousAccountNames -notcontains $accountName) {
                throw "Changing test account identities requires -Clean: $accountName"
            }
        }
        foreach ($account in @($previousMetadata.testAccounts.accounts)) {
            $accountPath = Join-Path $dbRunDirectory ([string]$account.relativeFile)
            Assert-File $accountPath "evolved CFileDB comparison account"
            if ((Get-Item -LiteralPath $accountPath).Length -ne [long]$account.size) {
                throw "Evolved comparison account has an invalid record size: $accountPath"
            }
        }
        $metadata.testAccounts = $previousMetadata.testAccounts
    }
    else {
    if ($null -eq $accountProvisioner) {
        throw "The source-built account provisioner was not produced."
    }
    $accountProvisionLog = Join-Path $logsRoot "account-provisioner-run.log"
    $accountProvisionArguments = if ($PrepareFieldFixture) {
        @(
            "--prepare-field-fixture",
            $TestAccountOne,
            $TestAccountTwo,
            $TestAccountPassword
        )
    }
    elseif ($SynchronizeTestAccounts) {
        @(
            "--synchronize-existing",
            $TestAccountOne,
            $TestAccountTwo,
            $TestAccountPassword
        )
    }
    elseif ($useProvidedStateSnapshot) {
        @(
            "--validate-existing",
            $TestAccountOne,
            $TestAccountTwo,
            $TestAccountPassword
        )
    }
    else {
        @(
            $TestAccountOne,
            $TestAccountTwo,
            $TestAccountPassword
        )
    }
    $savedLocation = (Get-Location).Path
    $savedPreference = $ErrorActionPreference
    try {
        Set-Location -LiteralPath $dbRunDirectory
        $ErrorActionPreference = "Continue"
        $provisionOutput = @(
            & $accountProvisioner.executable @accountProvisionArguments 2>&1 |
                ForEach-Object { [string]$_ }
        )
        $provisionExitCode = $LASTEXITCODE
    }
    finally {
        $ErrorActionPreference = $savedPreference
        Set-Location -LiteralPath $savedLocation
    }
    $provisionOutput | Set-Content -LiteralPath $accountProvisionLog -Encoding UTF8
    if ($provisionExitCode -ne 0) {
        throw "Official CFileDB test-account provisioning/validation failed with exit code $provisionExitCode. See $accountProvisionLog"
    }
    $provisionResult = $provisionOutput[-1] | ConvertFrom-Json
    if (-not [bool]$provisionResult.passwordsMatch) {
        throw "The two comparison account passwords do not match TestAccountPassword."
    }
    if (-not [bool]$provisionResult.equivalent) {
        throw "The two official CFileDB account records are not semantically equivalent for shadow execution."
    }
    if ($PrepareFieldFixture -and -not [bool]$provisionResult.fieldFixture) {
        throw "The source-built CFileDB provisioner did not confirm the requested Field fixture."
    }

    $testAccountEntries = New-Object Collections.Generic.List[object]
    foreach ($accountName in @($TestAccountOne, $TestAccountTwo)) {
        $accountPath = Join-Path $dbRunDirectory "account\$($accountName.Substring(0, 1))\$accountName"
        Assert-File $accountPath "validated CFileDB comparison account"
        if ((Get-Item -LiteralPath $accountPath).Length -ne [int]$provisionResult.accountFileSize) {
            throw "Comparison account size differs from sizeof(STRUCT_ACCOUNTFILE): $accountPath"
        }
        $testAccountEntries.Add([ordered]@{
            account = $accountName
            relativeFile = Get-RelativePath $dbRunDirectory $accountPath
            size = (Get-Item -LiteralPath $accountPath).Length
            sha256 = (Get-FileHash -Algorithm SHA256 -LiteralPath $accountPath).Hash
        })
    }
    $localAccountConfig = [ordered]@{
        schemaVersion = 1
        warning = "Local deterministic test credentials only; never reuse this password."
        accounts = @(
            [ordered]@{ role = "native"; username = $TestAccountOne },
            [ordered]@{ role = "wasm"; username = $TestAccountTwo }
        )
        password = $TestAccountPassword
    }
    $localAccountConfigPath = Join-Path $manifestsRoot "test-accounts.local.json"
    Write-JsonFile $localAccountConfigPath $localAccountConfig
    $metadata.testAccounts = [ordered]@{
        creationPath = if ($PrepareFieldFixture) {
            "provided state snapshot -> CFileDB master-to-shadow synchronization -> four-class Field fixture -> CFileDB::DBWriteAccount/DBReadAccount validation"
        }
        elseif ($SynchronizeTestAccounts) {
            "provided state snapshot -> CFileDB master-to-shadow synchronization -> CFileDB::DBReadAccount validation"
        }
        elseif ($useProvidedStateSnapshot) {
            "provided state snapshot -> CFileDB::DBReadAccount validation"
        }
        else {
            "CFileDB::AddAccount -> CFileDB::DBWriteAccount"
        }
        validationMode = [string]$provisionResult.mode
        provisioner = $accountProvisioner
        provisionerRunLog = $accountProvisionLog
        localCredentialFile = $localAccountConfigPath
        passwordSha256 = Get-StringSha256 $TestAccountPassword
        passwordsMatch = [bool]$provisionResult.passwordsMatch
        semanticallyEquivalent = [bool]$provisionResult.equivalent
        synchronizedFromMaster = [bool]$SynchronizeTestAccounts
        fieldFixture = [bool]$PrepareFieldFixture
        fieldFixtureContract = if ($PrepareFieldFixture) {
            [ordered]@{
                name = "four-class-normal-skills-v1"
                slots = @("TK", "FM", "BM", "HT")
                level = 400
                hp = 5000
                mp = 5000
                stats = 500
                coin = 1000000
                learnedSkill0 = "0x00FFFFFF"
                learnedSkill1 = "0x00000000"
                skillBar = @(0..19)
                carryItems = @(801, 2426, 2366)
                position = @(2096, 2096)
            }
        }
        else {
            $null
        }
        semanticNormalization = [string]$provisionResult.normalization
        accountFileSize = [int]$provisionResult.accountFileSize
        accounts = $testAccountEntries.ToArray()
    }
    }

    $metadata.runtime = if ($reuseExistingOutput) {
        [ordered]@{
            root = $runtimeServerRoot
            mode = "incremental-binary-update"
            evolvedStatePreserved = $true
            dataCopiedCount = 0
            precompiledExcludedCount = 0
            precompiledExcluded = @()
            stateImport = $null
            compareLogDirectories = $compareLogDirectories
            loopbackConfiguration = $loopbackResults
            updatedExecutables = @(
                $builtProjects | ForEach-Object { $_.runtimeExecutable }
            )
            files = $null
        }
    }
    else {
        [ordered]@{
            root = $runtimeServerRoot
            mode = "fresh-runtime"
            evolvedStatePreserved = $false
            dataCopiedCount = $runtimeCopy.copied.Count
            precompiledExcludedCount = $runtimeCopy.excluded.Count
            precompiledExcluded = $runtimeCopy.excluded.ToArray()
            stateImport = $providedStateImport
            compareLogDirectories = $compareLogDirectories
            loopbackConfiguration = $loopbackResults
            updatedExecutables = @(
                $builtProjects | ForEach-Object { $_.runtimeExecutable }
            )
            files = Get-FileInventory $runtimeServerRoot
        }
    }
    Write-JsonFile (Join-Path $manifestsRoot "runtime-inventory.json") $metadata.runtime

    if ($reuseExistingOutput) {
        $metadata.snapshot = $previousMetadata.snapshot
    }
    else {
        foreach ($stateName in @("account", "char", "capsule")) {
            $stateSource = Join-Path $runtimeServerRoot "DBSrv\run\$stateName"
            Assert-Directory $stateSource "DBSrv $stateName state directory"
            Copy-Item -LiteralPath $stateSource -Destination (Join-Path $snapshotRoot $stateName) -Recurse
        }
        $snapshotFiles = Get-FileInventory $snapshotRoot
        foreach ($snapshotFile in $snapshotFiles) {
            $snapshotPath = Join-Path $snapshotRoot $snapshotFile.path
            if (Test-IsPortableExecutable $snapshotPath) {
                throw "Portable executable found in flat-file snapshot: $snapshotPath"
            }
        }
        $metadata.snapshot = [ordered]@{
            root = $snapshotRoot
            origin = if ($useProvidedStateSnapshot) {
                "provided-state-snapshot"
            }
            else {
                "provisioned-test-accounts"
            }
            inputInventoryManifest = if ($useProvidedStateSnapshot) {
                Join-Path $manifestsRoot "provided-state-input-inventory.json"
            }
            else {
                $null
            }
            stateDirectories = @("account", "char", "capsule")
            fileCount = $snapshotFiles.Count
            files = $snapshotFiles
        }
    }
    Write-JsonFile (Join-Path $manifestsRoot "baseline-state-inventory.json") $metadata.snapshot

    $metadata.status = "succeeded"
    $metadata.completedUtc = [DateTime]::UtcNow.ToString("o")
    Write-JsonFile $metadataPath $metadata

    Write-Host "Server source build succeeded."
    foreach ($builtProject in $builtProjects) {
        Write-Host "$($builtProject.name): $($builtProject.executable)"
        Write-Host "SHA-256: $($builtProject.sha256)"
    }
    Write-Host "Runtime: $runtimeServerRoot"
    Write-Host "Baseline snapshot: $snapshotRoot"
    Write-Host "Manifest: $metadataPath"
}
catch {
    $metadata.status = "failed"
    $metadata.completedUtc = [DateTime]::UtcNow.ToString("o")
    $metadata.error = $_.Exception.Message
    Write-JsonFile $metadataPath $metadata
    throw
}
