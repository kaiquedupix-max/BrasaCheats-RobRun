$ErrorActionPreference = 'Stop'

$rvRoot = Split-Path -Parent $PSScriptRoot
$source = [IO.File]::ReadAllText((Join-Path $rvRoot 'rtcio.c'))
$abi = [IO.File]::ReadAllText((Join-Path $rvRoot 'rtcio_abi.h'))

# Retired APC/TRACE subsystem must not exist in source or ABI.
foreach ($needle in @(
    'IOCTL_RTCIO_TRACE', 'RTCIO_TRACE_PKT', 'RTCIO_IF_',
    'KeInitializeApc', 'KeInsertQueueApc', 'RtcioTraceEnsurePage',
    'RtcioHandleTrace', 'TraceApcKernelRoutine', 'g_trace_stub',
    'g_trace_page', 'g_trace_mutex', 'PAGE_EXECUTE_READWRITE',
    'PsGetNextProcessThread'
)) {
    if ($source.Contains($needle) -or $abi.Contains($needle)) {
        throw "Retired trace/APC artifact still present: $needle"
    }
}

# No kernel debug prints (DbgSetDebugPrintCallback would receive them).
if ($source -match 'DbgPrint\w*\s*\(') {
    throw 'DbgPrint/DbgPrintEx calls remain in driver source.'
}

# One persona-aligned pool tag instead of unique cheat tags.
$tags = [regex]::Matches($source, "RTCIO_POOL_TAG\s+'([^']+)'")
if ($tags.Count -ne 1 -or $tags[0].Groups[1].Value -ne 'NvvH') {
    throw 'Driver must define RTCIO_POOL_TAG as NvvH.'
}
foreach ($old in @("'hDKK'", "'kpAK'", "'vrDK'", "'txDK'")) {
    if ($source.Contains($old)) { throw "Old pool tag remains: $old" }
}

# Device / symlink / driver names match the nvvhci persona.
foreach ($name in @(
    '\\Device\\NvvHci', '\\DosDevices\\NvvHci', '\\Driver\\NvvHci'
)) {
    if (-not $source.Contains($name)) { throw "Missing renamed device object: $name" }
}
if ($source -match '(?i)rtcio' -and $source -match 'Device\\RtcIo') {
    throw 'Old RtcIo device name remains.'
}
if ($source.IndexOf('RtcIo', [StringComparison]::Ordinal) -ge 0) {
    throw 'Old RtcIo string remains.'
}

Write-Output 'PASS: TRACE/APC subsystem removed from source and ABI.'
Write-Output 'PASS: no DbgPrint/DbgPrintEx calls in driver source.'
Write-Output 'PASS: single persona pool tag NvvH.'
Write-Output 'PASS: device objects renamed to NvvHci.'
