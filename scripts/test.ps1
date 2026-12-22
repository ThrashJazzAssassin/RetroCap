param(
    [string]$Configuration = 'Debug'
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$repoRoot = Split-Path -Parent $PSScriptRoot
$binDir   = Join-Path $repoRoot "build-ninja\$Configuration"
$testsExe = Join-Path $binDir 'RetroCapTests.exe'
$smokeExe = Join-Path $binDir 'ClapLoadSmokeTest.exe'

if (-not (Test-Path $testsExe)) {
    throw "Test executable not found: $testsExe (run scripts/build.ps1 first)"
}

Write-Host "Running $testsExe ..."
& $testsExe
if ($LASTEXITCODE -ne 0) {
    exit $LASTEXITCODE
}

if (Test-Path $smokeExe) {
    Write-Host "Running $smokeExe ..."
    & $smokeExe
    if ($LASTEXITCODE -ne 0) {
        exit $LASTEXITCODE
    }
}

Write-Host "TEST_OK ($Configuration)"
