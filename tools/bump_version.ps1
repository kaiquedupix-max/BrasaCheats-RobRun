param([string]$LoaderCpp)
$content = Get-Content $LoaderCpp -Raw
if ($content -match '#define LOADER_VERSION\s+"(\d+)\.(\d+)\.(\d+)"') {
    $maj = $Matches[1]; $min = $Matches[2]; $patch = [int]$Matches[3] + 1
    $newVer = "$maj.$min.$patch"
    $content = $content -replace '#define LOADER_VERSION\s+"[\d.]+"', "#define LOADER_VERSION    `"$newVer`""
    Set-Content $LoaderCpp $content -Encoding UTF8
    Write-Output $newVer
} else {
    Write-Error "LOADER_VERSION not found in $LoaderCpp"
    exit 1
}
