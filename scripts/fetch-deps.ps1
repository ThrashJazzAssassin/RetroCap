Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$repoRoot = Split-Path -Parent $PSScriptRoot
$lockPath = Join-Path $repoRoot 'deps.lock'
$clapDir  = Join-Path $repoRoot 'libs\clap'
$clapHdr  = Join-Path $clapDir 'include\clap\clap.h'

if (Test-Path $clapHdr) {
    Write-Host "clap already present at $clapDir"
    exit 0
}

if (-not (Test-Path $lockPath)) {
    throw "Missing deps.lock at $lockPath"
}

$props = @{}
foreach ($line in Get-Content $lockPath) {
    $trimmed = $line.Trim()
    if ($trimmed.Length -eq 0 -or $trimmed.StartsWith('#')) { continue }
    $eq = $trimmed.IndexOf('=')
    if ($eq -gt 0) {
        $key = $trimmed.Substring(0, $eq).Trim()
        $val = $trimmed.Substring($eq + 1).Trim()
        $props[$key] = $val
    }
}

$repo = $props['CLAP_REPO']
$ref  = $props['CLAP_REF']
if (-not $repo -or -not $ref) {
    throw "deps.lock must define CLAP_REPO and CLAP_REF"
}

New-Item -ItemType Directory -Force -Path (Split-Path -Parent $clapDir) | Out-Null
Write-Host "Fetching $repo @ $ref into $clapDir ..."
& git clone --depth 1 --branch $ref $repo $clapDir
if ($LASTEXITCODE -ne 0) {
    throw "git clone failed with exit code $LASTEXITCODE"
}

if (-not (Test-Path $clapHdr)) {
    throw "Expected header missing after clone: $clapHdr"
}

Write-Host "FETCH_DEPS_OK"
