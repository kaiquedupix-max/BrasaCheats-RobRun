param(
    [Parameter(Mandatory = $true)][string]$LoaderPath,
    [Parameter(Mandatory = $true)][string]$LogPath,
    [Parameter(Mandatory = $true)][string]$OverlayPath,
    [Parameter(Mandatory = $true)][string]$DriverPath
)

$ErrorActionPreference = 'Stop'

# Defect: hashing the staging files did not prove which bytes the loader embedded.
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class EmbeddedResourceApi {
    [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
    public static extern IntPtr LoadLibraryExW(string name, IntPtr file, uint flags);
    [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
    public static extern IntPtr FindResourceW(IntPtr module, IntPtr name, IntPtr type);
    [DllImport("kernel32.dll", SetLastError=true)]
    public static extern IntPtr LoadResource(IntPtr module, IntPtr resource);
    [DllImport("kernel32.dll", SetLastError=true)]
    public static extern IntPtr LockResource(IntPtr data);
    [DllImport("kernel32.dll", SetLastError=true)]
    public static extern uint SizeofResource(IntPtr module, IntPtr resource);
    [DllImport("kernel32.dll", SetLastError=true)]
    public static extern bool FreeLibrary(IntPtr module);
}
'@

$module = [EmbeddedResourceApi]::LoadLibraryExW(
    (Resolve-Path -LiteralPath $LoaderPath).Path, [IntPtr]::Zero, 0x2)
if ($module -eq [IntPtr]::Zero) { throw "LoadLibraryEx failed: $([Runtime.InteropServices.Marshal]::GetLastWin32Error())" }

try {
    $repoRoot = Split-Path -Parent $PSScriptRoot

    # Guard: the embedded TSA root must be the certificate that actually signed
    # the driver's timestamp. A stale asset verifies fine here but leaves every
    # client without that root unable to close the chain (TRUST_E_TIME_STAMP /
    # 0x80096005), so fail the build instead of shipping it.
    $tsaAsset = Join-Path $repoRoot 'loadercf\assets\tsa-root.cer'
    $driverSig = Get-AuthenticodeSignature -LiteralPath $DriverPath
    if (-not $driverSig.TimeStamperCertificate) {
        throw "Driver '$DriverPath' carries no timestamp; embedded TSA root cannot be validated"
    }
    $embeddedTsa = New-Object System.Security.Cryptography.X509Certificates.X509Certificate2 $tsaAsset
    if ($embeddedTsa.Thumbprint -ne $driverSig.TimeStamperCertificate.Thumbprint) {
        throw ("Embedded TSA root $($embeddedTsa.Thumbprint) is not the driver's " +
               "timestamper $($driverSig.TimeStamperCertificate.Thumbprint)")
    }
    $tsaLine = "[TSA] embedded root matches driver timestamper thumbprint=$($embeddedTsa.Thumbprint)"
    Write-Output $tsaLine
    Add-Content -LiteralPath $LogPath -Value $tsaLine -Encoding UTF8

    $items = @(
        @{ Id = 104; Name = 'overlay'; Path = $OverlayPath },
        @{ Id = 110; Name = 'signed driver'; Path = $DriverPath },
        @{ Id = 120; Name = 'root certificate'; Path = (Join-Path $repoRoot 'loadercf\assets\tsa-root.cer') },
        @{ Id = 121; Name = 'signer certificate'; Path = (Join-Path $repoRoot 'loadercf\assets\signer.cer') },
        @{ Id = 122; Name = 'intermediate certificate'; Path = (Join-Path $repoRoot 'loadercf\assets\intermediate.cer') }
    )
    foreach ($item in $items) {
        if (-not (Test-Path -LiteralPath $item.Path -PathType Leaf)) {
            throw "Missing expected $($item.Name) file: $($item.Path)"
        }
        $resource = [EmbeddedResourceApi]::FindResourceW(
            $module, [IntPtr]$item.Id, [IntPtr]10)
        if ($resource -eq [IntPtr]::Zero) { throw "Missing embedded $($item.Name) resource $($item.Id)" }
        $size = [EmbeddedResourceApi]::SizeofResource($module, $resource)
        $loaded = [EmbeddedResourceApi]::LoadResource($module, $resource)
        $pointer = [EmbeddedResourceApi]::LockResource($loaded)
        if ($size -eq 0 -or $pointer -eq [IntPtr]::Zero) { throw "Could not read embedded $($item.Name) resource" }
        $bytes = New-Object byte[] ([int]$size)
        [Runtime.InteropServices.Marshal]::Copy($pointer, $bytes, 0, $bytes.Length)
        $sha = [BitConverter]::ToString([Security.Cryptography.SHA256]::Create().ComputeHash($bytes)).Replace('-', '').ToLowerInvariant()
        $expected = (Get-FileHash -LiteralPath $item.Path -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($sha -ne $expected) {
            throw "Embedded $($item.Name) resource $($item.Id) hash mismatch: actual=$sha expected=$expected"
        }
        $line = "[EMBEDDED] $($item.Name) resource=$($item.Id) bytes=$size sha256=$sha verified=1"
        Write-Output $line
        Add-Content -LiteralPath $LogPath -Value $line -Encoding UTF8
    }

    foreach ($item in @(
        @{ Id = 102; Name = 'legacy mapper' },
        @{ Id = 103; Name = 'unsigned driver' }
    )) {
        $resource = [EmbeddedResourceApi]::FindResourceW(
            $module, [IntPtr]$item.Id, [IntPtr]10)
        if ($resource -ne [IntPtr]::Zero) {
            throw "Unexpected embedded $($item.Name) resource $($item.Id)"
        }
    }
}
finally {
    [void][EmbeddedResourceApi]::FreeLibrary($module)
}
