# Downloads the dependencies into third_party/: the prebuilt raylib release for
# MSVC x64, and dr_flac.h (FLAC decoding, which the prebuilt raylib leaves out)
# from the same raylib release's sources. Both are checked against a pinned SHA-256.
# Usage: powershell -ExecutionPolicy Bypass -File scripts/fetch_raylib.ps1

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'

$version = '6.2'
$name    = "raylib-${version}_win64_msvc16"
$sha256  = '8467b5dd6db4d7ab942f3148a3d30d93be6ed9b2fab88069d177e59604268ebd'
$flacSha = '4c4ecf25e31e0766871db99e31c1867524bf5aa5cd1b5e442177ffbeb6c0c183'

$root   = Split-Path -Parent $PSScriptRoot
$dest   = Join-Path $root 'third_party'
$target = Join-Path $dest 'raylib'
New-Item -ItemType Directory -Force $dest | Out-Null

if (Test-Path (Join-Path $target 'include\raylib.h')) {
    Write-Host "raylib $version already present in third_party/raylib"
} else {
    $zip = Join-Path $dest "$name.zip"
    $url = "https://github.com/raysan5/raylib/releases/download/$version/$name.zip"
    Write-Host "Downloading $url"
    Invoke-WebRequest -Uri $url -OutFile $zip -UseBasicParsing
    $actual = (Get-FileHash -Algorithm SHA256 $zip).Hash.ToLower()
    if ($sha256 -and ($actual -ne $sha256)) {
        Remove-Item $zip
        throw "SHA-256 mismatch for $name.zip: expected $sha256, got $actual"
    }
    Write-Host "SHA-256: $actual"
    Expand-Archive -Path $zip -DestinationPath $dest -Force
    if (Test-Path $target) { Remove-Item -Recurse -Force $target }
    Rename-Item (Join-Path $dest $name) 'raylib'
    Remove-Item $zip
    Write-Host "raylib $version ready in third_party/raylib"
}

$flacDir = Join-Path $dest 'dr_libs'
$flac = Join-Path $flacDir 'dr_flac.h'
if (Test-Path $flac) {
    Write-Host "dr_flac.h already present in third_party/dr_libs"
} else {
    New-Item -ItemType Directory -Force $flacDir | Out-Null
    $url = "https://raw.githubusercontent.com/raysan5/raylib/$version/src/external/dr_flac.h"
    Write-Host "Downloading $url"
    Invoke-WebRequest -Uri $url -OutFile $flac -UseBasicParsing
    $actual = (Get-FileHash -Algorithm SHA256 $flac).Hash.ToLower()
    if ($actual -ne $flacSha) {
        Remove-Item $flac
        throw "SHA-256 mismatch for dr_flac.h: expected $flacSha, got $actual"
    }
    Write-Host "dr_flac.h ready in third_party/dr_libs (SHA-256 $actual)"
}
