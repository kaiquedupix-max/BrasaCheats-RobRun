$ErrorActionPreference = 'Stop'

$sourcePath = Join-Path $PSScriptRoot '..\rtcio.c'
$abiPath = Join-Path $PSScriptRoot '..\rtcio_abi.h'
$source = [System.IO.File]::ReadAllText((Resolve-Path $sourcePath))
$abi = [System.IO.File]::ReadAllText((Resolve-Path $abiPath))

if ($abi -notmatch '#define RTCIO_BUILD_ID\s+4102u') {
    throw 'Driver build ID must be 4102.'
}
if ($source -notmatch '#define MC_MAX_POINTER_CLASS_INDEX\s+256u') {
    throw 'Resolver must scan a bounded range of 256 PointerClass indices.'
}
if ($source -notmatch 'index\s*<\s*MC_MAX_POINTER_CLASS_INDEX') {
    throw 'PointerClass scan does not use the configured bound.'
}
if (-not $source.Contains('if (index >= 100)')) {
    throw 'Resolver must format three-digit PointerClass indices.'
}
if (-not $source.Contains('IoGetDeviceObjectPointer(&name')) {
    throw 'Resolver must continue resolving candidates through the I/O manager.'
}
if ($source -notmatch 'if \(!NT_SUCCESS\(result\)\) \{\s*RtcioRingLog\(MC_LOG_ERROR, result,') {
    throw 'Resolver must ring-log when the bounded scan finds no usable device.'
}

$probeStart = $source.IndexOf('static NTSTATUS RtcioDoProbeWork(')
$probeEnd = $source.IndexOf('static NTSTATUS HandleIoctl(', $probeStart)
if ($probeStart -lt 0 -or $probeEnd -lt 0) {
    throw 'Could not locate RtcioDoProbeWork.'
}
$probe = $source.Substring($probeStart, $probeEnd - $probeStart)
if (-not $probe.Contains('oldDirectUsable')) {
    throw 'PROBE must preserve a healthy direct cache across re-resolution failures.'
}
if (-not $probe.Contains('if (directUsable) {')) {
    throw 'PROBE must preserve a direct cache resolved concurrently after detach.'
}
if ($probe.IndexOf('if (directUsable) {') -gt
    $probe.IndexOf('} else if (oldDirectUsable) {')) {
    throw 'PROBE must prefer the newer direct cache over the detached snapshot.'
}
if (-not $probe.Contains('if (!selfTestOk && directUsable) {')) {
    throw 'PROBE must keep the direct route when only the callback self-test fails.'
}
if (-not $probe.Contains('return STATUS_INSUFFICIENT_RESOURCES;')) {
    throw 'PROBE must preserve queue-full deferral handling.'
}

Write-Output 'PASS: driver build ID is 4102.'
Write-Output 'PASS: resolver scans PointerClass00 through PointerClass255.'
Write-Output 'PASS: exhausted scans emit a diagnostic.'
Write-Output 'PASS: PROBE preserves its detached cache or a concurrently resolved direct cache.'
Write-Output 'PASS: PROBE keeps the direct route when only callback self-test fails.'
