param(
    [Parameter(Mandatory = $true)][string]$LoaderPath,
    [Parameter(Mandatory = $true)][string]$LogPath,
    [Parameter(Mandatory = $true)][string]$OverlayPath,
    [Parameter(Mandatory = $true)][string]$DriverPath,
    [switch]$AllowUnsignedCandidate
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

    # Guard both the compiled root pin and the timestamp chain. The timestamp
    # signer is a leaf; compare the chain's terminal root, not the leaf itself.
    $tsaAsset = Join-Path $repoRoot 'loadercf\assets\tsa-root.cer'
    $expectedRootSha256 = '30CE8894E5D3CF7CC549A9024AB228C3D34C153B38EDAE561095D1683D6BF6EA'
    $actualRootSha256 = (Get-FileHash -LiteralPath $tsaAsset -Algorithm SHA256).Hash.ToUpperInvariant()
    if ($actualRootSha256 -ne $expectedRootSha256) {
        throw "Embedded TSA root hash mismatch: actual=$actualRootSha256 expected=$expectedRootSha256"
    }
    $driverSig = Get-AuthenticodeSignature -LiteralPath $DriverPath
    $embeddedTsa = New-Object System.Security.Cryptography.X509Certificates.X509Certificate2 $tsaAsset
    if ($driverSig.Status -eq 'NotSigned' -and $AllowUnsignedCandidate) {
        $tsaLine = "[TSA] unsigned candidate; chain check deferred until operator signing; root sha256=$actualRootSha256"
    } else {
        if (-not $driverSig.TimeStamperCertificate) {
            throw "Driver '$DriverPath' carries no RFC 3161 timestamp; the embedded TSA root cannot be validated"
        }
        $tsaChain = New-Object System.Security.Cryptography.X509Certificates.X509Chain
        try {
            $tsaChain.ChainPolicy.RevocationMode =
                [System.Security.Cryptography.X509Certificates.X509RevocationMode]::NoCheck
            $tsaChain.ChainPolicy.VerificationFlags =
                [System.Security.Cryptography.X509Certificates.X509VerificationFlags]::AllowUnknownCertificateAuthority
            $tsaChain.ChainPolicy.ExtraStore.Add($embeddedTsa) | Out-Null
            $timestampPolicy = New-Object System.Security.Cryptography.Oid '1.3.6.1.5.5.7.3.8'
            $tsaChain.ChainPolicy.ApplicationPolicy.Add($timestampPolicy) | Out-Null
            $chainBuilt = $tsaChain.Build($driverSig.TimeStamperCertificate)
            # BrasaCheats TSA Fixed is self-signed: chain of length 1 is correct.
            if (-not $chainBuilt -or $tsaChain.ChainElements.Count -lt 1) {
                $statuses = ($tsaChain.ChainStatus | ForEach-Object { $_.Status }) -join ','
                throw "Could not build the timestamp certificate chain to the pinned root (status=$statuses)"
            }
            $chainRoot = $tsaChain.ChainElements[
                $tsaChain.ChainElements.Count - 1].Certificate
            if ($chainRoot.Thumbprint -ne $embeddedTsa.Thumbprint) {
                throw ("Timestamp chain terminates at $($chainRoot.Thumbprint), " +
                       "not the pinned TSA root $($embeddedTsa.Thumbprint)")
            }
            $tsaLine = "[TSA] timestamp leaf chains to embedded root sha256=$actualRootSha256 root_sha1=$($embeddedTsa.Thumbprint)"
        } finally {
            if ($tsaChain) { $tsaChain.Dispose() }
        }
    }
    Write-Output $tsaLine
    Add-Content -LiteralPath $LogPath -Value $tsaLine -Encoding UTF8

    $items = @(
        @{ Id = 104; Name = 'overlay'; Path = $OverlayPath },
        @{ Id = 110; Name = 'driver payload'; Path = $DriverPath },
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
