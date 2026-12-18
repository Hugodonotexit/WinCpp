# Configures, builds and tests one CMake preset. Finds MSVC and vcpkg when the shell does not have them yet.
#   powershell -ExecutionPolicy Bypass -File cpp\scripts\build.ps1                  # release + tests
#   powershell -ExecutionPolicy Bypass -File cpp\scripts\build.ps1 -Preset asan
#   powershell -ExecutionPolicy Bypass -File cpp\scripts\build.ps1 -Preset fuzz -NoTest
param([string]$Preset = 'release', [switch]$NoTest)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent

if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path $vswhere)) { throw 'Visual Studio (or its Build Tools) with the C++ workload is required.' }
    $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vs) { throw 'No Visual Studio installation has the MSVC x64 tools.' }
    $vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
    cmd /c "`"$vcvars`" >nul && set" | ForEach-Object {
        if ($_ -match '^([^=]+)=(.*)$') { Set-Item -Path "env:$($Matches[1])" -Value $Matches[2] }
    }
}
if (-not $env:VCPKG_ROOT -or -not (Test-Path (Join-Path $env:VCPKG_ROOT 'scripts\buildsystems\vcpkg.cmake'))) {
    $found = @($env:VCPKG_INSTALLATION_ROOT, 'C:\vcpkg', (Join-Path $env:USERPROFILE 'vcpkg')) |
        Where-Object { $_ -and (Test-Path (Join-Path $_ 'scripts\buildsystems\vcpkg.cmake')) } | Select-Object -First 1
    if (-not $found) { throw 'vcpkg was not found: set VCPKG_ROOT to its folder.' }
    $env:VCPKG_ROOT = $found
}

Push-Location $root
try {
    cmake --preset $Preset
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    cmake --build --preset $Preset
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
    if (-not $NoTest) {
        ctest --preset $Preset
        if ($LASTEXITCODE) { exit $LASTEXITCODE }
    }
} finally {
    Pop-Location
}
