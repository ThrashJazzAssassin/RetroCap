param(
    [switch]$Fast,
    [string]$Configuration = '',
    [switch]$Clean
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

if ([string]::IsNullOrWhiteSpace($Configuration)) {
    $Configuration = if ($Fast) { 'Debug' } else { 'Release' }
}

$repoRoot = Split-Path -Parent $PSScriptRoot
$buildDir = Join-Path $repoRoot 'build-ninja'

$vsPath = $null
$vswhere = 'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe'
if (Test-Path $vswhere) {
    $detected = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if ($detected -and (Test-Path $detected)) {
        $vsPath = $detected.Trim()
    }
}
if (-not $vsPath) {
    $fallback = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools'
    if (Test-Path $fallback) {
        $vsPath = $fallback
    }
}
if (-not $vsPath) {
    throw "Could not locate Visual Studio 2022 C++ Build Tools."
}

$vcvars = Join-Path $vsPath 'VC\Auxiliary\Build\vcvars64.bat'
$cmake  = Join-Path $vsPath 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
$ninja  = Join-Path $vsPath 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe'

foreach ($tool in @($vcvars, $cmake, $ninja)) {
    if (-not (Test-Path $tool)) {
        throw "Required build tool not found: $tool"
    }
}

if ($Clean -and (Test-Path $buildDir)) {
    Write-Host "Cleaning $buildDir ..."
    Remove-Item -Recurse -Force $buildDir
}

$ninjaArg = $ninja -replace '\\', '/'
$cmdLine = "call `"$vcvars`" >nul && `"$cmake`" -S `"$repoRoot`" -B `"$buildDir`" -G `"Ninja Multi-Config`" -DCMAKE_MAKE_PROGRAM=`"$ninjaArg`" -DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded && `"$cmake`" --build `"$buildDir`" --config $Configuration"

Write-Host "Building RetroCap ($Configuration) ..."
& cmd.exe /c $cmdLine
if ($LASTEXITCODE -ne 0) {
    exit $LASTEXITCODE
}
Write-Host "BUILD_OK ($Configuration)"
