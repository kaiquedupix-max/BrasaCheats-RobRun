param(
    [Parameter(Mandatory = $true)][string]$LoaderPath,
    [Parameter(Mandatory = $true)][string]$SourcePath,
    [Parameter(Mandatory = $true)][string]$ArtifactsPath
)

$ErrorActionPreference = 'Stop'

if (-not (Test-Path -LiteralPath $LoaderPath -PathType Leaf)) {
    throw "Loader executable not found: $LoaderPath"
}
if (-not (Test-Path -LiteralPath $SourcePath -PathType Leaf)) {
    throw "Loader source not found: $SourcePath"
}

$source = Get-Content -LiteralPath $SourcePath -Raw
$match = [regex]::Match(
    $source,
    '(?m)^\s*#define\s+LOADER_VERSION\s+"([0-9]+\.[0-9]+\.[0-9]+)"\s*$'
)
if (-not $match.Success) {
    # LOADER_VERSION is a macro alias for RR_VERSION in version.h (single-source build).
    # Read the version directly from version.h sitting next to loader.cpp.
    $versionH = Join-Path (Split-Path $SourcePath) '..\overlay-source\version.h'
    if (-not (Test-Path -LiteralPath $versionH)) {
        throw 'Could not read a numeric LOADER_VERSION from loader.cpp or version.h.'
    }
    $vhContent = Get-Content -LiteralPath $versionH -Raw
    $vhMatch = [regex]::Match($vhContent, '(?m)^\s*#define\s+RR_VERSION\s+"([0-9]+\.[0-9]+\.[0-9]+)"')
    if (-not $vhMatch.Success) {
        throw 'Could not read RR_VERSION from version.h.'
    }
    $version = $vhMatch.Groups[1].Value
} else {
    $version = $match.Groups[1].Value
}
$bytes = [System.IO.File]::ReadAllBytes($LoaderPath)
$ascii = [System.Text.Encoding]::ASCII.GetString($bytes)
$expectedMarker = "BRASA_LOADER_VERSION=$version" + [char]0
if (-not $ascii.Contains($expectedMarker)) {
    throw "Loader payload version marker does not match source version $version."
}

New-Item -ItemType Directory -Path $ArtifactsPath -Force | Out-Null
$destination = Join-Path $ArtifactsPath "BrasaCheats_Loader_v$version.exe"
Copy-Item -LiteralPath $LoaderPath -Destination $destination -Force
$hash = (Get-FileHash -LiteralPath $destination -Algorithm SHA256).Hash
Write-Output "[PACKAGE] version=$version path=$destination sha256=$hash"
