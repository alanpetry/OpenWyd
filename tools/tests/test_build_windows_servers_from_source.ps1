[CmdletBinding()]
param()

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$repoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot "..\.."))
$toolPath = Join-Path $repoRoot "tools\build_windows_servers_from_source.ps1"
$runnerPath = Join-Path $repoRoot "tools\run_windows_servers.ps1"
$artifactsRoot = Join-Path $repoRoot "artifacts"
$testId = "$PID-$([Guid]::NewGuid().ToString('N'))"
$tempRoot = Join-Path ([IO.Path]::GetTempPath()) "openwyd-server-build-test-$testId"
$stateSnapshotRoot = Join-Path ([IO.Path]::GetTempPath()) "openwyd-state-snapshot-test-$testId"
$invalidStateSnapshotRoot = Join-Path ([IO.Path]::GetTempPath()) "openwyd-state-snapshot-invalid-$testId"
$ignoredFixture = Join-Path $artifactsRoot "server-build-safety-fixture-$testId"
$snapshotOverlapRoot = Join-Path $artifactsRoot "server-build-state-overlap-$testId"

function Test-PathWithin {
    param([string]$Candidate, [string]$Parent)
    $candidatePath = [IO.Path]::GetFullPath($Candidate).TrimEnd('\', '/')
    $parentPath = [IO.Path]::GetFullPath($Parent).TrimEnd('\', '/')
    return $candidatePath.Equals($parentPath, [StringComparison]::OrdinalIgnoreCase) -or
        $candidatePath.StartsWith(
            $parentPath + [IO.Path]::DirectorySeparatorChar,
            [StringComparison]::OrdinalIgnoreCase
        )
}

function Invoke-Tool {
    param([string[]]$Arguments)
    $savedPreference = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    try {
        $lines = @(
            & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $toolPath @Arguments 2>&1 |
                ForEach-Object { [string]$_ }
        )
        $exitCode = $LASTEXITCODE
    }
    finally {
        $ErrorActionPreference = $savedPreference
    }
    return [ordered]@{
        exitCode = $exitCode
        output = $lines -join [Environment]::NewLine
    }
}

function Assert-Succeeds {
    param([string]$Name, [string[]]$Arguments)
    $result = Invoke-Tool $Arguments
    if ($result.exitCode -ne 0) {
        throw "$Name failed unexpectedly ($($result.exitCode)):`n$($result.output)"
    }
    Write-Host "PASS: $Name"
}

function Assert-Fails {
    param([string]$Name, [string[]]$Arguments, [string]$Pattern)
    $result = Invoke-Tool $Arguments
    if ($result.exitCode -eq 0) {
        throw "$Name unexpectedly succeeded."
    }
    if ($result.output -notmatch $Pattern) {
        throw "$Name failed for the wrong reason. Expected /$Pattern/:`n$($result.output)"
    }
    Write-Host "PASS: $Name"
}

function New-MinimalBundle {
    param([string]$Root)
    foreach ($directory in @(
        "Source\Code\DBSrv",
        "Source\Code\TMSrv",
        "Server\Common",
        "Server\DBSrv\run",
        "Server\TMSrv\run"
    )) {
        New-Item -ItemType Directory -Force -Path (Join-Path $Root $directory) | Out-Null
    }
    $project = @"
<?xml version="1.0" encoding="utf-8"?>
<Project DefaultTargets="Build" xmlns="http://schemas.microsoft.com/developer/msbuild/2003">
  <ItemGroup><ClCompile Include="Server.cpp" /></ItemGroup>
</Project>
"@
    [IO.File]::WriteAllText((Join-Path $Root "Source\Code\DBSrv\DBSrv.vcxproj"), $project)
    [IO.File]::WriteAllText((Join-Path $Root "Source\Code\TMSrv\TMSrv.vcxproj"), $project)
}

try {
    $builderText = [IO.File]::ReadAllText($toolPath)
    $runnerText = [IO.File]::ReadAllText($runnerPath)
    foreach ($fastPathMarker in @(
        '$reuseExistingOutput = $false',
        '-PreviousFiles $previousSourceFiles',
        '$staleSources = New-Object Collections.Generic.List[object]',
        '"incremental-binary-update"',
        'evolvedStatePreserved = $true',
        '$metadata.snapshot = $previousMetadata.snapshot'
    )) {
        if (-not $builderText.Contains($fastPathMarker)) {
            throw "Incremental server build is missing: $fastPathMarker"
        }
    }
    if (
        $runnerText.Contains("function Assert-FlatFileState") -or
        $runnerText.Contains("Test account differs from the deterministic baseline")
    ) {
        throw "Server Start must accept evolved flat-file state by default."
    }
    if (-not $runnerText.Contains(
            "Test account has an invalid flat-file record size"
        )) {
        throw "Server Start lost its structural test-account safeguard."
    }
    Write-Host "PASS: incremental server build preserves evolved runtime state"

    if ($builderText -notmatch
        "char\* firstAccount = useExisting \? argv\[2\] : argv\[1\];" -or
        $builderText -notmatch
        "char\* secondAccount = useExisting \? argv\[3\] : argv\[2\];" -or
        $builderText -notmatch
        "char\* password = useExisting \? argv\[4\] : argv\[3\];" -or
        $builderText -match
        "const char\* firstAccount = validateExisting") {
        throw "Generated CFileDB provisioner must pass writable argv buffers to the official non-const AddAccount signature."
    }
    Write-Host "PASS: account provisioner preserves official mutable AddAccount inputs"

    foreach ($requiredFixtureSource in @(
        "PrepareFieldFixtureAccount",
        "mob->Learned[0] = 0x00FFFFFFu;",
        "mob->Learned[1] = 0u;",
        "mob->SkillBar[index] = static_cast<char>(index);",
        "SetFixtureItem(&mob->Carry[0], 801);",
        "SetFixtureItem(&mob->Carry[1], 2426);",
        "SetFixtureItem(&mob->Carry[2], 2366);",
        "database->DBWriteAccount(&first)",
        "database->DBWriteAccount(&second)",
        "--prepare-field-fixture"
    )) {
        if (-not $builderText.Contains($requiredFixtureSource)) {
            throw "Generated CFileDB Field fixture is missing: $requiredFixtureSource"
        }
    }
    Write-Host "PASS: Field fixture uses official CFileDB read/write and explicit class-skill contract"

    New-MinimalBundle $tempRoot
    New-MinimalBundle $ignoredFixture
    foreach ($stateName in @("account\C", "char", "capsule")) {
        New-Item -ItemType Directory -Force -Path (Join-Path $stateSnapshotRoot $stateName) | Out-Null
    }
    [IO.File]::WriteAllBytes(
        (Join-Path $stateSnapshotRoot "account\C\CMPNATIVE"),
        [byte[]]@(1, 2, 3, 4)
    )
    [IO.File]::WriteAllBytes(
        (Join-Path $stateSnapshotRoot "account\C\CMPWASM"),
        [byte[]]@(5, 6, 7, 8)
    )
    foreach ($stateName in @("account\C", "char", "capsule")) {
        New-Item -ItemType Directory -Force -Path (Join-Path $snapshotOverlapRoot $stateName) | Out-Null
    }
    [IO.File]::WriteAllBytes(
        (Join-Path $snapshotOverlapRoot "account\C\CMPNATIVE"),
        [byte[]]@(1)
    )
    [IO.File]::WriteAllBytes(
        (Join-Path $snapshotOverlapRoot "account\C\CMPWASM"),
        [byte[]]@(2)
    )
    $safeOutput = Join-Path $artifactsRoot "server-build-safety-output-$testId"

    Assert-Succeeds "safe external bundle validates" @(
        "-ValidateOnly",
        "-RepoRoot", $repoRoot,
        "-ServerSourceRoot", $tempRoot,
        "-OutputRoot", $safeOutput
    )

    Assert-Succeeds "safe supplied state snapshot validates" @(
        "-ValidateOnly",
        "-RepoRoot", $repoRoot,
        "-ServerSourceRoot", $tempRoot,
        "-StateSnapshotRoot", $stateSnapshotRoot,
        "-OutputRoot", $safeOutput
    )

    Assert-Fails "account synchronization requires an explicit state snapshot" @(
        "-ValidateOnly",
        "-RepoRoot", $repoRoot,
        "-ServerSourceRoot", $tempRoot,
        "-OutputRoot", $safeOutput,
        "-SynchronizeTestAccounts"
    ) "requires StateSnapshotRoot"

    Assert-Fails "Field fixture requires explicit account synchronization" @(
        "-ValidateOnly",
        "-RepoRoot", $repoRoot,
        "-ServerSourceRoot", $tempRoot,
        "-StateSnapshotRoot", $stateSnapshotRoot,
        "-OutputRoot", $safeOutput,
        "-PrepareFieldFixture"
    ) "requires SynchronizeTestAccounts"

    foreach ($stateName in @("account\C", "char")) {
        New-Item -ItemType Directory -Force -Path (Join-Path $invalidStateSnapshotRoot $stateName) | Out-Null
    }
    [IO.File]::WriteAllBytes(
        (Join-Path $invalidStateSnapshotRoot "account\C\CMPNATIVE"),
        [byte[]]@(1)
    )
    [IO.File]::WriteAllBytes(
        (Join-Path $invalidStateSnapshotRoot "account\C\CMPWASM"),
        [byte[]]@(2)
    )
    Assert-Fails "supplied state snapshot requires exact directories" @(
        "-ValidateOnly",
        "-RepoRoot", $repoRoot,
        "-ServerSourceRoot", $tempRoot,
        "-StateSnapshotRoot", $invalidStateSnapshotRoot,
        "-OutputRoot", $safeOutput
    ) "exactly account, char, and capsule"

    Assert-Fails "supplied state snapshot cannot overlap output" @(
        "-ValidateOnly",
        "-RepoRoot", $repoRoot,
        "-ServerSourceRoot", $tempRoot,
        "-StateSnapshotRoot", $snapshotOverlapRoot,
        "-OutputRoot", (Join-Path $snapshotOverlapRoot "output")
    ) "must not overlap"

    Assert-Fails "filesystem root is rejected as source" @(
        "-ValidateOnly",
        "-RepoRoot", $repoRoot,
        "-ServerSourceRoot", ([IO.Path]::GetPathRoot($repoRoot)),
        "-RuntimeDataRoot", (Join-Path $tempRoot "Server"),
        "-OutputRoot", $safeOutput
    ) "filesystem root"

    Assert-Fails "repository root is rejected as source" @(
        "-ValidateOnly",
        "-RepoRoot", $repoRoot,
        "-ServerSourceRoot", $repoRoot,
        "-RuntimeDataRoot", (Join-Path $tempRoot "Server"),
        "-OutputRoot", $safeOutput
    ) "repository root"

    Assert-Fails "repository root is rejected as output" @(
        "-ValidateOnly",
        "-RepoRoot", $repoRoot,
        "-ServerSourceRoot", $tempRoot,
        "-OutputRoot", $repoRoot
    ) "strict descendant"

    Assert-Fails "artifacts root itself is rejected as output" @(
        "-ValidateOnly",
        "-RepoRoot", $repoRoot,
        "-ServerSourceRoot", $tempRoot,
        "-OutputRoot", $artifactsRoot
    ) "strict descendant"

    Assert-Fails "overlapping source and output are rejected" @(
        "-ValidateOnly",
        "-RepoRoot", $repoRoot,
        "-ServerSourceRoot", $ignoredFixture,
        "-OutputRoot", (Join-Path $ignoredFixture "output")
    ) "must not overlap"

    Assert-Fails "tracked source location is rejected" @(
        "-ValidateOnly",
        "-RepoRoot", $repoRoot,
        "-ServerSourceRoot", (Join-Path $repoRoot "tools"),
        "-RuntimeDataRoot", (Join-Path $tempRoot "Server"),
        "-OutputRoot", $safeOutput
    ) "below ignored artifacts"

    Assert-Fails "duplicate test accounts are rejected" @(
        "-ValidateOnly",
        "-RepoRoot", $repoRoot,
        "-ServerSourceRoot", $tempRoot,
        "-OutputRoot", $safeOutput,
        "-TestAccountOne", "SAMEACCOUNT",
        "-TestAccountTwo", "sameaccount"
    ) "must be distinct"

    Assert-Fails "oversized official password is rejected" @(
        "-ValidateOnly",
        "-RepoRoot", $repoRoot,
        "-ServerSourceRoot", $tempRoot,
        "-OutputRoot", $safeOutput,
        "-TestAccountPassword", "twelvechars!"
    ) "1-11 printable ASCII"
}
finally {
    if ((Test-Path -LiteralPath $tempRoot) -and
        (Test-PathWithin $tempRoot ([IO.Path]::GetTempPath()))) {
        Remove-Item -LiteralPath $tempRoot -Recurse -Force
    }
    foreach ($stateRoot in @($stateSnapshotRoot, $invalidStateSnapshotRoot)) {
        if ((Test-Path -LiteralPath $stateRoot) -and
            (Test-PathWithin $stateRoot ([IO.Path]::GetTempPath()))) {
            Remove-Item -LiteralPath $stateRoot -Recurse -Force
        }
    }
    if ((Test-Path -LiteralPath $ignoredFixture) -and
        (Test-PathWithin $ignoredFixture $artifactsRoot)) {
        Remove-Item -LiteralPath $ignoredFixture -Recurse -Force
    }
    if ((Test-Path -LiteralPath $snapshotOverlapRoot) -and
        (Test-PathWithin $snapshotOverlapRoot $artifactsRoot)) {
        Remove-Item -LiteralPath $snapshotOverlapRoot -Recurse -Force
    }
}

Write-Host "All server build safety tests passed."
