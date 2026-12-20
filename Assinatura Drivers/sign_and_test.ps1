[CmdletBinding(SupportsShouldProcess = $true, ConfirmImpact = 'High')]
param(
    [Parameter(Mandatory = $true)]
    [ValidatePattern('^[0-9A-Fa-f]{40}$')]
    [string]$SignerThumbprint,

    [Parameter(Mandatory = $true)]
    [ValidateSet('CurrentUser', 'LocalMachine')]
    [string]$CertificateStore,

    [Parameter(Mandatory = $true)]
    [uri]$TimestampUrl,

    [switch]$Execute
)

$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path -Parent $PSScriptRoot
$driverPath = Join-Path $repoRoot 'build\unsigned\rtcio.sys'
$stagePath = Join-Path $repoRoot 'tools\loader\nvvhci.sys'
$backupDir = Join-Path (Split-Path -Parent $repoRoot) 'backup'
$signtool = Join-Path $PSScriptRoot 'bin\signtool.exe'
$buildScript = Join-Path $repoRoot 'build_loader.bat'
$trustSource = Join-Path $repoRoot 'loadercf\trust.cpp'
$abiSource = Join-Path $repoRoot 'rtcio\rtcio_abi.h'
$loaderSource = Join-Path $repoRoot 'loader\loader.cpp'

foreach ($path in @($driverPath, $stagePath, $signtool, $buildScript,
                    $trustSource, $abiSource, $loaderSource)) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "Required handoff file is missing: $path"
    }
}
if ($TimestampUrl.Scheme -notin @('http', 'https')) {
    throw 'TimestampUrl must use HTTP or HTTPS.'
}
if (-not (Test-Path -LiteralPath $backupDir -PathType Container)) {
    if ($Execute) { New-Item -ItemType Directory -Path $backupDir | Out-Null }
    else { Write-Host "Backup directory will be created on execute: $backupDir" }
}

$expectedBuild = 0
$abiText = [IO.File]::ReadAllText($abiSource)
$loaderText = [IO.File]::ReadAllText($loaderSource)
if ($abiText -notmatch '(?m)^#define RTCIO_BUILD_ID\s+(\d+)u') {
    throw 'Could not read RTCIO_BUILD_ID from rtcio_abi.h.'
}
$expectedBuild = [int]$Matches[1]
if ($loaderText -notmatch '(?m)^#define RTCIO_BUILD_ID\s+(\d+)u' -or
    [int]$Matches[1] -ne $expectedBuild) {
    throw 'Loader and driver source build IDs differ.'
}
$overlaySource = [IO.File]::ReadAllText((Join-Path $repoRoot 'overlay-source\rr_mem.c'))
if ($overlaySource -notmatch '(?m)^#define RTCIO_BUILD_ID\s+(\d+)u' -or
    [int]$Matches[1] -ne $expectedBuild) {
    throw 'Overlay and driver source build IDs differ.'
}

$trustText = [IO.File]::ReadAllText($trustSource)
if ($trustText -notmatch '(?s)kSignerThumbprint\s*=\s*"([0-9A-Fa-f]{40})"') {
    throw 'Could not read the loader-pinned signer thumbprint.'
}
$pinnedSigner = $Matches[1].ToUpperInvariant()
$thumb = ($SignerThumbprint -replace '\s', '').ToUpperInvariant()
if ($thumb -ne $pinnedSigner) {
    throw "Signer $thumb does not match the loader pin $pinnedSigner. Update and review the signer chain separately."
}
if ($TimestampUrl.AbsoluteUri -match 'example\.invalid|localhost|127\.0\.0\.1') {
    throw 'Supply an approved, running RFC 3161 TSA endpoint; no timestamp server is bundled.'
}

$storePath = "Cert:\$CertificateStore\My"
$cert = Get-ChildItem -Path $storePath |
    Where-Object { $_.Thumbprint -eq $thumb } |
    Select-Object -First 1
if (-not $cert) {
    throw "Pinned signer $thumb is not present in $storePath."
}
if (-not $cert.HasPrivateKey) {
    throw 'The pinned signer certificate has no accessible private key.'
}
$now = Get-Date
if ($now -lt $cert.NotBefore -or $now -gt $cert.NotAfter) {
    throw "Pinned signer is not currently valid ($($cert.NotBefore) to $($cert.NotAfter)); no clock adjustment is permitted."
}
$codeSigningEku = $cert.Extensions |
    Where-Object { $_ -is [Security.Cryptography.X509Certificates.X509EnhancedKeyUsageExtension] } |
    ForEach-Object { $_.EnhancedKeyUsages } |
    Where-Object { $_.Value -eq '1.3.6.1.5.5.7.3.3' }
if (-not $codeSigningEku) {
    throw 'Pinned signer certificate lacks the Code Signing EKU.'
}

$candidate = Join-Path (Split-Path -Parent $driverPath) 'rtcio-signed.candidate.sys'
if (Test-Path -LiteralPath $candidate) {
    throw "Refusing to overwrite signing candidate: $candidate"
}
$sourceHash = (Get-FileHash -LiteralPath $driverPath -Algorithm SHA256).Hash
$stageHash = (Get-FileHash -LiteralPath $stagePath -Algorithm SHA256).Hash
Write-Host "Unsigned driver : $driverPath"
Write-Host "Driver SHA-256  : $sourceHash"
Write-Host "Build ID        : $expectedBuild"
Write-Host "Staging target  : $stagePath (current SHA-256 $stageHash)"
Write-Host "Backup directory: $backupDir"
Write-Host "Signer          : $($cert.Subject) [$thumb]"
Write-Host "RFC 3161 TSA    : $TimestampUrl"
Write-Host "SignTool        : $signtool"
Write-Host 'This script does not install/start a service, load a driver, alter the clock, or edit certificate stores.'
if (-not $Execute) {
    Write-Host 'PLAN ONLY. No signing or staging changes were made. Add -Execute after all trust and signer prerequisites are met.'
    return
}
if (-not $PSCmdlet.ShouldProcess($stagePath, 'Sign a temporary driver, verify it, back up the current payload, and stage the signed copy')) {
    return
}

Copy-Item -LiteralPath $driverPath -Destination $candidate
$arguments = @(
    'sign', '/v', '/fd', 'sha256', '/ph',
    '/s', 'My', '/sha1', $thumb,
    '/tr', $TimestampUrl.AbsoluteUri, '/td', 'sha256'
)
if ($CertificateStore -eq 'LocalMachine') { $arguments += '/sm' }
$arguments += $candidate
& $signtool @arguments
if ($LASTEXITCODE -ne 0) {
    throw "SignTool signing failed ($LASTEXITCODE); unsigned input and staged payload were not changed."
}
& $signtool verify /kp /v $candidate
if ($LASTEXITCODE -ne 0) {
    throw "Kernel-policy verification failed ($LASTEXITCODE); staged payload was not changed."
}

$signedSignature = Get-AuthenticodeSignature -LiteralPath $candidate
if (-not $signedSignature.TimeStamperCertificate) {
    throw 'Signed candidate contains no timestamp certificate; staging was not changed.'
}
$backupName = 'nvvhci.sys.pre-build{0}.{1}.bak' -f $expectedBuild, (Get-Date -Format 'yyyyMMdd-HHmmss')
$backupPath = Join-Path $backupDir $backupName
if (Test-Path -LiteralPath $backupPath) {
    throw "Refusing to overwrite rollback payload: $backupPath"
}
[IO.Directory]::CreateDirectory($backupDir) | Out-Null

if (Test-Path -LiteralPath $stagePath) {
    [IO.File]::Replace($candidate, $stagePath, $backupPath, $true)
} else {
    [IO.File]::Move($candidate, $stagePath)
}

$stageSignature = Get-AuthenticodeSignature -LiteralPath $stagePath
if (-not $stageSignature.TimeStamperCertificate) {
    throw 'Staged payload lost its timestamp certificate.'
}
$stagedHash = (Get-FileHash -LiteralPath $stagePath -Algorithm SHA256).Hash
Write-Host "Staged SHA-256 : $stagedHash"
Write-Host "Rollback copy  : $backupPath"

Push-Location $repoRoot
try {
    & $buildScript
    if ($LASTEXITCODE -ne 0) {
        throw "Package build/embedded-resource validation failed ($LASTEXITCODE). The previous staged payload is preserved at $backupPath."
    }
} finally {
    Pop-Location
}
Write-Host 'Package build and embedded-resource hash checks passed. No driver install or runtime test was performed.'
