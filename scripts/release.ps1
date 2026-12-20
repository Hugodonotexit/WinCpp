# Makes the folder of a release: builds the release preset, gathers the exes, writes manifest.txt and signs it.
# The owner's tool: it needs the secret key file, which is read by wincpp-sign only and never copied anywhere.
#   powershell -ExecutionPolicy Bypass -File scripts\release.ps1
#   powershell -ExecutionPolicy Bypass -File scripts\release.ps1 -SecretKey D:\keys\wincpp-secret.key -PublicKey D:\keys\wincpp-public.key
# The version is the one in CMakeLists.txt (project(WinCpp VERSION ...)): raise it there first, an install refuses
# a release that is not newer than itself. Upload everything in the folder to the address in update-source.cmake.
param(
    [string]$SecretKey = (Join-Path $env:USERPROFILE '.wincpp\update-secret.key'),
    [string]$PublicKey = (Join-Path $env:USERPROFILE '.wincpp\update-public.key'),
    [string]$Out,
    [string]$Source,    # another file in place of update-source.cmake (for trying the script)
    [switch]$SkipBuild  # take build\release as it is
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
if (-not $Out) { $Out = Join-Path $root 'build\release-out' }
if (-not $Source) { $Source = Join-Path $root 'update-source.cmake' }

function Read-Setting([string]$name) {
    $line = Select-String -Path $Source -Pattern ('^\s*set\(\s*' + $name + '\s+"([^"]*)"\s*\)') | Select-Object -First 1
    if ($line) { $line.Matches[0].Groups[1].Value } else { '' }
}

foreach ($file in $SecretKey, $PublicKey) {
    if (-not (Test-Path $file)) { throw "Key file not found: $file. Make the pair once with: wincpp-sign keygen <secret-key-file> <public-key-file>" }
}
$root_full = [IO.Path]::GetFullPath($root).TrimEnd('\') + '\'
if ([IO.Path]::GetFullPath($SecretKey).StartsWith($root_full, [StringComparison]::OrdinalIgnoreCase)) {
    throw 'The secret key file lies inside the repository. Move it out first: it must never be committed.'
}
$key = (Get-Content $PublicKey -TotalCount 1).Trim()
$wanted = Read-Setting 'WINCPP_OWNER_UPDATE_KEY'
$address = Read-Setting 'WINCPP_OWNER_UPDATE_URL'
if (-not $wanted -or -not $address) { throw "Fill in WINCPP_OWNER_UPDATE_KEY and WINCPP_OWNER_UPDATE_URL in $Source first. The key is: $key" }
if ($wanted -ne $key) { throw "The public key in $PublicKey is not the one in $Source. Installs would refuse this release." }
if ($address -notmatch '^https://') { throw 'The update address must begin with https://' }

$version = (Select-String -Path (Join-Path $root 'CMakeLists.txt') -Pattern 'project\(WinCpp VERSION ([0-9.]+)').Matches[0].Groups[1].Value
if (-not $SkipBuild) {
    & powershell -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'build.ps1') -Preset release
    if ($LASTEXITCODE) { throw 'The build or its tests failed: no release.' }
}
$bin = Join-Path $root 'build\release\bin'
$sign = Join-Path $bin 'wincpp-sign.exe'
if (-not (Test-Path $sign)) { throw "Not built yet: $sign" }

if (Test-Path $Out) { Remove-Item -Recurse -Force $Out }
New-Item -ItemType Directory $Out | Out-Null
# everything an install can hold; the owner's tool and the tests are never part of a release
Get-ChildItem $bin -Filter 'wincpp-*.exe' | Where-Object { $_.Name -notin 'wincpp-sign.exe', 'wincpp-tests.exe' } | Copy-Item -Destination $Out

& $sign manifest $Out "v$version" | Out-Null
if ($LASTEXITCODE) { throw 'wincpp-sign manifest failed.' }
& $sign sign $SecretKey (Join-Path $Out 'manifest.txt') | Out-Null
if ($LASTEXITCODE) { throw 'wincpp-sign sign failed.' }
& $sign verify $PublicKey (Join-Path $Out 'manifest.txt')
if ($LASTEXITCODE) { throw 'The signature just made does not verify: nothing to upload.' }

# the one-file installers for new installs: beside the release, not in its manifest
foreach ($name in 'WinCpp.exe', 'wincpp-setup.exe') {
    $setup = Join-Path $root "build\release\setup\$name"
    if (Test-Path $setup) { Copy-Item $setup $Out }
}

"Release v$version is in $Out"
"Upload every file in it to $address"
