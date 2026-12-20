$ErrorActionPreference = 'Stop'

$sourcePath = Join-Path $PSScriptRoot '..\rtcio.c'
$abiPath = Join-Path $PSScriptRoot '..\rtcio_abi.h'
$source = [System.IO.File]::ReadAllText((Resolve-Path $sourcePath))
$abi = [System.IO.File]::ReadAllText((Resolve-Path $abiPath))

if ($abi -notmatch '#define RTCIO_BUILD_ID\s+4101u') {
    throw 'Driver build ID must be 4101.'
}

$handlerStart = $source.IndexOf('static NTSTATUS HandleIoctl(')
$dispatchStart = $source.IndexOf('NTSTATUS DriverDispatch(', $handlerStart)
if ($handlerStart -lt 0 -or $dispatchStart -lt 0) {
    throw 'Could not locate HandleIoctl and DriverDispatch.'
}

$handler = $source.Substring($handlerStart, $dispatchStart - $handlerStart)
foreach ($ioctl in @(
    'IOCTL_RTCIO_INJECT',
    'IOCTL_RTCIO_QUEUE_CAPACITY',
    'IOCTL_RTCIO_INJECT_BUFFERED',
    'IOCTL_RTCIO_PROBE',
    'IOCTL_RTCIO_RESELECT'
)) {
    if (-not $handler.Contains($ioctl)) {
        throw "Missing mouse-input handler for $ioctl."
    }
}

$probeStart = $handler.IndexOf('if (ioctl == IOCTL_RTCIO_PROBE)')
$probeEnd = $handler.IndexOf('if (ioctl == IOCTL_RTCIO_MOVE)', $probeStart)
if ($probeStart -lt 0 -or $probeEnd -lt 0) {
    throw 'Could not locate PROBE/MOVE dispatch order.'
}

Write-Output 'PASS: mouse-input IOCTL handlers are dispatched.'
Write-Output 'PASS: driver build ID is 4101.'

$unloadStart = $source.LastIndexOf('VOID DriverUnloadDummy(')
if ($unloadStart -lt 0) {
    throw 'Could not locate DriverUnloadDummy.'
}
$unload = $source.Substring($unloadStart)
$acquireDirect = $unload.IndexOf('ExTryToAcquireFastMutex(&g_mc_direct_mtx)')
$acquireInit = $unload.IndexOf('ExTryToAcquireFastMutex(&g_mc_init_mtx)')
$releaseInit = $unload.IndexOf('ExReleaseFastMutex(&g_mc_init_mtx)')
$releaseDirect = $unload.IndexOf('ExReleaseFastMutex(&g_mc_direct_mtx)')
if ($acquireDirect -lt 0 -or $acquireInit -lt 0 -or
    $releaseInit -lt 0 -or $releaseDirect -lt 0 -or
    $acquireDirect -ge $acquireInit -or $releaseInit -ge $releaseDirect) {
    throw 'DriverUnloadDummy must release fast mutexes in reverse acquisition order.'
}

Write-Output 'PASS: DriverUnloadDummy releases nested fast mutexes in LIFO order.'
