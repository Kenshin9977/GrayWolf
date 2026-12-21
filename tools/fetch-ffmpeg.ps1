# Fetches the pinned librempeg build (librempeg is an FFmpeg fork; its Windows build is published by
# github.com/Kenshin9977/librempeg-windows-builds: shared DLLs, MSVC import libs, headers), checks its
# SHA-256 and unpacks it into <repo>\x64\ffmpeg\{include,lib,bin}. GrayWolf's video preview
# delay-loads those DLLs. Nothing is compiled. CI runs it before the build; locally, once (or with
# -Zip <a copy of the same archive>).
param(
    [string]$Zip = '',
    [string]$Out = (Join-Path $PSScriptRoot '..\x64\ffmpeg')
)
$ErrorActionPreference = 'Stop'

# The pin: bump all three together (the release's .sha256 asset gives the hash).
$Tag    = 'v7'
$Name   = 'librempeg-07128d3748-patched-win64-shared'
$Sha256 = 'ac8da572c10a1724f470854a18badb7b0d78be8cf3bcc62f4baea62d38283350'
$Url    = "https://github.com/Kenshin9977/librempeg-windows-builds/releases/download/$Tag/$Name.zip"

$Out = [IO.Path]::GetFullPath($Out)
$Stamp = Join-Path $Out 'pinned.txt'
if ((Test-Path $Stamp) -and ((Get-Content $Stamp -Raw).Trim() -eq $Sha256)) { "ffmpeg: $Name already in $Out"; exit 0 }
if ($Sha256 -notmatch '^[0-9a-f]{64}$') { throw "ffmpeg: no SHA-256 pinned yet for $Name (tools/fetch-ffmpeg.ps1)" }

$Tmp = Join-Path ([IO.Path]::GetTempPath()) ("gw-ffmpeg-" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Force $Tmp | Out-Null
try {
    if (-not $Zip) {
        $Zip = Join-Path $Tmp "$Name.zip"
        "ffmpeg: downloading $Url"
        Invoke-WebRequest -Uri $Url -OutFile $Zip -UseBasicParsing
    }
    $Got = (Get-FileHash -Algorithm SHA256 $Zip).Hash.ToLowerInvariant()
    if ($Got -ne $Sha256) { throw "ffmpeg: sha256 mismatch ($Got, pinned $Sha256)" }

    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $Unz = Join-Path $Tmp 'x'
    [IO.Compression.ZipFile]::ExtractToDirectory($Zip, $Unz)
    $Root = Join-Path $Unz $Name

    # the build's own layout: bin (DLLs), lib (MSVC import libs, delay-loadable), include
    if (Test-Path $Out) { Remove-Item -Recurse -Force $Out }
    New-Item -ItemType Directory -Force $Out | Out-Null
    foreach ($D in 'bin', 'lib', 'include') { Copy-Item -Recurse (Join-Path $Root $D) (Join-Path $Out $D) }
    foreach ($F in 'LICENSE.txt', 'SOURCE.txt') { Copy-Item (Join-Path $Root $F) (Join-Path $Out "bin\LIBREMPEG-$F") }
    # what the build links or is compiled against (x265; NVIDIA's and AMD's encoder headers), when the build has them
    foreach ($F in 'LICENSE-x265.txt', 'LICENSE-nv-codec-headers.txt', 'LICENSE-AMF.txt') {
        if (Test-Path (Join-Path $Root $F)) { Copy-Item (Join-Path $Root $F) (Join-Path $Out "bin\LIBREMPEG-$F") }
    }
    Set-Content -Path $Stamp -Value $Sha256
    "ffmpeg: $Name unpacked to $Out"
}
finally { Remove-Item -Recurse -Force $Tmp -ErrorAction SilentlyContinue }
