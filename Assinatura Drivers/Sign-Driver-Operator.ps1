[CmdletBinding(SupportsShouldProcess = $true, ConfirmImpact = 'High')]
param(
    [Parameter(Mandatory = $true)]
    [string]$DriverPath,

    [Parameter(Mandatory = $true)]
    [string]$OutputPath,

    [Parameter(Mandatory = $true)]
    [ValidatePattern('^[0-9A-Fa-f]{40}$')]
    [string]$SignerThumbprint,

    [Parameter(Mandatory = $true)]
    [ValidateSet('CurrentUser', 'LocalMachine')]
    [string]$CertificateStore,

    [Parameter(Mandatory = $true)]
    [uri]$TimestampUrl,

    [string]$SigntoolPath,
    [string]$CrossCertificatePath,

    [switch]$Execute
)

$ErrorActionPreference = 'Stop'
if ([string]::IsNullOrWhiteSpace($SigntoolPath)) {
    $SigntoolPath = Join-Path $PSScriptRoot 'bin\signtool.exe'
}

if (-not (Test-Path -LiteralPath $DriverPath -PathType Leaf)) {
    throw "Unsigned driver not found: $DriverPath"
}

$source = (Resolve-Path -LiteralPath $DriverPath).Path
$output = [IO.Path]::GetFullPath($OutputPath)
if ([string]::Equals($source, $output, [StringComparison]::OrdinalIgnoreCase)) {
    throw 'OutputPath must differ from DriverPath; the unsigned input is never overwritten.'
}
if (Test-Path -LiteralPath $output) {
    throw "Refusing to overwrite existing output: $output"
}
if ($TimestampUrl.Scheme -notin @('http', 'https')) {
    throw 'TimestampUrl must use HTTP or HTTPS.'
}
if ($CrossCertificatePath -and
    -not (Test-Path -LiteralPath $CrossCertificatePath -PathType Leaf)) {
    throw "Cross-certificate file not found: $CrossCertificatePath"
}

$thumb = ($SignerThumbprint -replace '\s', '').ToUpperInvariant()
$storePath = "Cert:\$CertificateStore\My"
$cert = Get-ChildItem -Path $storePath |
    Where-Object { $_.Thumbprint -eq $thumb } |
    Select-Object -First 1
if (-not $cert) {
    throw "Signer certificate $thumb is not present in $storePath."
}
if (-not $cert.HasPrivateKey) {
    throw 'The selected certificate has no accessible private key.'
}
$now = Get-Date
if ($now -lt $cert.NotBefore -or $now -gt $cert.NotAfter) {
    throw "Signer certificate is not currently valid ($($cert.NotBefore) to $($cert.NotAfter)). The script will not change the system clock."
}
$codeSigningEku = $cert.Extensions |
    Where-Object { $_ -is [Security.Cryptography.X509Certificates.X509EnhancedKeyUsageExtension] } |
    ForEach-Object { $_.EnhancedKeyUsages } |
    Where-Object { $_.Value -eq '1.3.6.1.5.5.7.3.3' }
if (-not $codeSigningEku) {
    throw 'The selected certificate does not contain the Code Signing EKU.'
}

$tool = Get-Command -Name $SigntoolPath -ErrorAction SilentlyContinue
if (-not $tool -and -not (Test-Path -LiteralPath $SigntoolPath -PathType Leaf)) {
    throw "SignTool was not found: $SigntoolPath"
}
$toolPath = if ($tool) { $tool.Source } else { (Resolve-Path -LiteralPath $SigntoolPath).Path }

$sourceHash = (Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash
Write-Host "Input SHA-256 : $sourceHash"
Write-Host "Input         : $source"
Write-Host "Output        : $output"
Write-Host "Signer        : $($cert.Subject) [$thumb]"
Write-Host "Timestamp URL : $TimestampUrl"
Write-Host 'No clock changes, certificate-store writes, service operations, or driver loads are performed.'

if (-not $Execute) {
    Write-Host 'Plan only. Re-run with -Execute after reviewing the inputs to create a signed copy.'
    return
}
if (-not $PSCmdlet.ShouldProcess($output, 'Create and verify a signed copy of the driver')) {
    return
}

$outputDirectory = Split-Path -Parent $output
if (-not (Test-Path -LiteralPath $outputDirectory -PathType Container)) {
    throw "Output directory does not exist: $outputDirectory"
}

Copy-Item -LiteralPath $source -Destination $output
$arguments = @(
    'sign', '/v', '/fd', 'sha256', '/ph',
    '/s', 'My', '/sha1', $thumb,
    '/tr', $TimestampUrl.AbsoluteUri, '/td', 'sha256'
)
if ($CertificateStore -eq 'LocalMachine') {
    $arguments += '/sm'
}
if ($CrossCertificatePath) {
    $arguments += @('/ac', (Resolve-Path -LiteralPath $CrossCertificatePath).Path)
}
$arguments += $output
& $toolPath @arguments
if ($LASTEXITCODE -ne 0) {
    throw "SignTool sign failed with exit code $LASTEXITCODE. The unsigned input remains unchanged."
}

& $toolPath verify /kp /v $output
if ($LASTEXITCODE -ne 0) {
    throw "Kernel-policy verification failed with exit code $LASTEXITCODE."
}

$signedHash = (Get-FileHash -LiteralPath $output -Algorithm SHA256).Hash
$signature = Get-AuthenticodeSignature -FilePath $output
Write-Host "Signed copy SHA-256: $signedHash"
Write-Host "Signature status   : $($signature.Status)"
Write-Host "Signer             : $($signature.SignerCertificate.Subject)"
Write-Host 'Signing is complete. This script did not install or start the driver.'
