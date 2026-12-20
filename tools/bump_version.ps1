param(
    [string]$VersionH   # path to overlay-source/version.h (single source of truth)
)
$content = Get-Content $VersionH -Raw
if ($content -match '#define RR_VERSION\s+"(\d+)\.(\d+)\.(\d+)"') {
    $maj = $Matches[1]; $min = $Matches[2]; $patch = [int]$Matches[3] + 1
    $newVer = "$maj.$min.$patch"
    $content = $content -replace '#define RR_VERSION\s+"[\d.]+"', "#define RR_VERSION `"$newVer`""
    Set-Content $VersionH $content -Encoding UTF8
    Write-Output $newVer
} else {
    Write-Error "RR_VERSION not found in $VersionH"
    exit 1
}
