# BSOD Analysis Report — `nvvhci.sys` (RtcIo kernel driver)

**Prepared for:** external Windows kernel specialist
**Date:** 17 December 2026
**Analysis scope:** five kernel minidumps from `C:\Windows\Minidump` (all written 2026-12-17), the matching driver binaries and private PDBs, and the current `rtcio/rtcio.c` source.
**System:** Windows 11 x64, kernel `10.0.22621`, 12 logical processors, time zone UTC-3.
**No runtime work was performed:** no driver was installed, started, stopped, or tested, and no signing or certificate-store changes were made during this analysis. No full memory dump is present (`C:\Windows\MEMORY.DMP` does not exist).

---

## 1. Executive summary

All five crashes occur in the third-party kernel driver **`nvvhci.sys`** (the RtcIo driver, build family 4096 / ABI 3). There are two distinct failure modes:

| Family | Bugcheck | Dumps | Faulting site | Driver build |
|---|---|---|---|---|
| **A** | `0x50` `PAGE_FAULT_IN_NONPAGED_AREA` | 3 | `nvvhci+0x3f14` = `RtcioFindService+0x274`, `rtcio.c:766` | PE stamp `6B23FCFC` (2 crashes) and `6B2420D4` (1 crash) |
| **B** | `0xE1` `WORKER_THREAD_RETURNED_AT_BAD_IRQL` | 2 | `nt!IopLoadUnloadDriver+0`, returned IRQL = 1 (`APC_LEVEL`) | PE stamp `6B1FE0C9` (older 14 Dec build) |

### Family A — `0x50` in `RtcioFindService` (the active crash)

`RtcioFindService` searches for the undocumented `CONNECT_DATA` pair (`ClassDeviceObject` and `MouseClassServiceCallback`) by scanning the **raw device extension** of a lower device object: it reads every 8-byte slot across `0x2000` bytes, accepts any value that is non-zero and 8-byte aligned, casts it to `PDEVICE_OBJECT`, and dereferences `candidate->DriverObject` at offset `+8`.

The faulting instruction is:

```asm
nvvhci+0x3f0f   mov  rax, qword ptr [rsp+58h]        ; rax = MouClass DRIVER_OBJECT (mouDrv)
nvvhci+0x3f14   cmp  qword ptr [rdx+8], rax           ; candidate->DriverObject == mouDrv
nvvhci+0x3f18   jne  ...
nvvhci+0x3f1a   mov  eax, dword ptr [rdx+48h]         ; candidate->DeviceType
nvvhci+0x3f1d   cmp  eax, 0Fh                         ; FILE_DEVICE_MOUSE
nvvhci+0x3f22   cmp  eax, 22h                         ; FILE_DEVICE_UNKNOWN
```

`rdx` is the candidate value loaded from the scanned extension slot. In all three dumps `rdx+8` is an unmapped kernel address, so the read at `nvvhci+0x3f14` raises bugcheck `0x50`:

- `0x50` is raised directly by the memory manager path `nt!MmAccessFault` → `nt!MiSystemFault` → `nt!KeBugCheckEx`; the surrounding `__try/__except` in `RtcioFindService` never gets a chance to handle it. Invalid nonpaged/system-space references of this kind are not delivered as catchable exceptions.
- The three crashed candidates have low 12 bits zero (so they pass both the non-null and `(value & 7) == 0` checks), but they are not valid `DEVICE_OBJECT` allocations:

| Dump | Candidate `rdx` (scanned value) | Scan offset in extension (`rcx`) | Fault address `rdx+8` |
|---|---|---|---|
| `121726-5640-01.dmp` | `ffff9381`ce03f000 | `0x98` | `ffff9381`ce03f008 |
| `121726-5687-01.dmp` | `fffffffe`00000000 | `0xc30` | `fffffffe`00000008 |
| `121726-6062-01.dmp` | `ffffffff`00000000 | `0x168` | `ffffffff`00000008 |

`0xffffffff00000000` and `0xfffffffe00000000` are not plausible live kernel allocations; they look like data from paired/encoded fields, bit masks, or stale bytes in the extension. The first (`0xffff9381ce03f000`) is in the canonical kernel range but is unmapped at the crash. The existing helper `RtcioIsKernelPointer` (`rtcio.c:921`) would accept all three (canonical, aligned), so an address-range check alone is not a fix.

At least one earlier crash on 14 December (`121426-5375-01.dmp`, documented in `rtcio/DRIVER_REPORT.md`) was the same logical site (`RtcioFindService+0x274`, then at RVA `+0x3204` in build 4091) with candidate `ffffd180`d9e3f000`, so this is a persistent bug, not a regression introduced by the latest rebuild.

### Family B — `0xE1` in `nt!IopLoadUnloadDriver` (older build unload bug)

The two `0xE1` dumps are from the older signed build `6B1FE0C9` (14 Dec). The worker routine is `nt!IopLoadUnloadDriver+0`, which invokes `DriverObject->DriverUnload`; it returned with IRQL = 1 (`APC_LEVEL`) instead of `PASSIVE_LEVEL`. The older `DriverUnloadDummy` acquired `g_mc_direct_mtx` and then `g_mc_init_mtx`, but released them in acquisition order (direct before init). Because each fast mutex saves and restores the IRQL that was current at acquisition, releasing direct first lowers IRQL to `PASSIVE_LEVEL`, and releasing init then restores `APC_LEVEL`. When both try-acquires succeed, the routine returns to `IopLoadUnloadDriver` at `APC_LEVEL`, producing `0xE1`.

The current source already contains a source-level fix: `rtcio.c:2722-2728` releases the fast mutexes in reverse acquisition order (`init` then `direct`) and adds an `ERESOURCE`/critical-region drain around teardown. The two later builds (`6B23FCFC`, `6B2420D4`) were built from that newer source; no `0xE1` dump exists for those builds (they die quickly on the `0x50` bug instead, so unload behavior of the newer builds is not proven by these dumps).

---

## 2. Crash inventory

Kernel crash times below are the dump `Debug session time` values (UTC-3). The dump file modification times lag each crash by roughly 30 seconds because of dump writing/reboot.

| # | Dump | Crash time (UTC-3) | Uptime | Bugcheck | Key args | Faulting site / thread | Loaded `nvvhci.sys` identity | Matching local file |
|---|---|---|---|---|---|---|---|---|
| 1 | `121726-6015-01.dmp` | 08:22:55.859 | 0d 12:14:48 | `0xE1` | P1 `fffff80074fcfec0` (worker routine), P2 `1` (IRQL), P3/P4 `fffa601e0caf0b0` | `nt!IopLoadUnloadDriver+0`; System worker (Cid 0004.39d4) | stamp `6B1FE0C9`, checksum `000156D9`, size `00020000` | `backup\pre-abi3-tools-loader-nvvhci.sys` (53,312 bytes, SHA-256 `EF9BCA5E…42A4E`) |
| 2 | `121726-5859-01.dmp` | 13:01:49.912 | 0d 4:38:12 | `0xE1` | P1 `fffff804067cfec0`, P2 `1`, P3/P4 `ffffe1085a3e70b0` | `nt!IopLoadUnloadDriver+0`; System worker (Cid 0004.1834) | stamp `6B1FE0C9`, checksum `000156D9`, size `00020000` | same as #1 |
| 3 | `121726-5640-01.dmp` | 14:38:35.719 | 0d 1:36:07 | `0x50` | P1 `ffff9381ce03f008`, P2 `0`, P3 `fffff803e7483f14`, P4 `0` | `nvvhci+0x3f14`; `BrasaCheats_Lo` (loader process) | stamp `6B23FCFC`, checksum `00018D4E`, size `00021000` | `artifacts\nvvhci.sys` (58,312 bytes, SHA-256 `0A013262…C452B`) |
| 4 | `121726-5687-01.dmp` | 14:40:20.414 | 0d 0:01:18 | `0x50` | P1 `fffffffe00000008`, P2 `0`, P3 `fffff804f4323f14`, P4 `2` | `nvvhci+0x3f14`; `BrasaCheats_Lo` | stamp `6B23FCFC`, checksum `00018D4E`, size `00021000` | same as #3 |
| 5 | `121726-6062-01.dmp` | 14:57:28.900 | 0d 0:16:40 | `0x50` | P1 `ffffffff00000008`, P2 `0`, P3 `fffff80711043f14`, P4 `2` | `nvvhci+0x3f14`; `BrasaCheats_Lo` | stamp `6B2420D4`, checksum `0001138F`, size `00021000` | `tools\loader\nvvhci.sys` (58,312 bytes, SHA-256 `5FA5107B…D51460`) |

Notes:
- All three `0x50` dumps have `P2 = 0`, meaning the fault was not a demand-paging/not-present fault; `MiSystemFault` treated the referenced kernel address as invalid.
- All three `0x50` crash images have `ImageSize 0x21000`; the two `0xE1` images have `ImageSize 0x20000`. Each was loaded at a separate randomized base; the symbol `nvvhci+0x3f14` is the RVA.
- `BrasaCheats_Lo` is the truncated process name shown in the minidump for the loader executable (`BrasaCheats_Loader.exe`).

### Build identity corroboration

| Build | PE timestamp | Checksum | Local file | SHA-256 (full) |
|---|---|---|---|---|
| old Dec 14 build | `6B1FE0C9` (Mon 14 Dec 09:27:53) | `0x156D9` | `backup\pre-abi3-tools-loader-nvvhci.sys` | `EF9BCA5EFAA35FC55E117D07E01371951A943FA2EC52BF697D000479CEC42A4E` |
| 12:17 build | `6B23FCFC` (Thu 17 Dec 12:17:16) | `0x18D4E` (signed file) | `artifacts\nvvhci.sys` | `0A01326230996966503370F4D21FFED61E7A358B82806482B493454E254C452B` |
| 12:17 build (other signed copy) | `6B23FCFC` | `0x14371` | `build\unsigned\rtcio.presign.sys` | `29811E902E3DF22E6593D87DCC7ADEC33D26447A143CE75F7D61ADB2397ABA09` |
| 14:50 build | `6B2420D4` (Thu 17 Dec 14:50:12) | `0x1138F` | `tools\loader\nvvhci.sys` | `5FA5107B7B801EEFE944B9DB4DB9B1C0467848756D7E638277BEB468E8D51460` |

`build\stamp.signed.txt` (written 13:15:55) records signing/installation of a 12:17-code build 4096 image with SHA-256 `29811E90…` (`build\unsigned\rtcio.presign.sys`). The 14:38/14:40 dumps report the same PE timestamp `6B23FCFC` but checksum `0x18D4E`, matching `artifacts\nvvhci.sys` (`0A013262…`). Both are 12:17 code; they differ only in the signed file layout/signature blob, not in the code at RVA `0x3f14` (bytes `48 39 42 08` in every 4096 build checked).

---

## 3. Family A — `0x50` at `nvvhci+0x3f14` (detailed)

### 3.1 Faulting context from the dumps

Disassembly recovered from the crashing image:

```asm
nvvhci+0x3f06  cmp     edi, 4
nvvhci+0x3f09  jae     nvvhci+0x3f8b
nvvhci+0x3f0f  mov     rax, qword ptr [rsp+58h]       ; MouClass DriverObject (mouDrv)
nvvhci+0x3f14  cmp     qword ptr [rdx+8], rax         ; <-- faults reading candidate->DriverObject
nvvhci+0x3f18  jne     nvvhci+0x3f2b
nvvhci+0x3f1a  mov     eax, dword ptr [rdx+48h]       ; candidate->DeviceType
nvvhci+0x3f1d  cmp     eax, 0Fh
nvvhci+0x3f20  je      nvvhci+0x3f27
nvvhci+0x3f22  cmp     eax, 22h
nvvhci+0x3f25  jne     nvvhci+0x3f2b
nvvhci+0x3f27  mov     al, 1
...
```

Trap-frame register state at the fault (obtained with `.trap <TrapFrame>` on each dump; `rax` is the loaded `mouDrv`, `rdx` is the candidate value, `rcx` is the byte offset into the device extension):

| Dump | `rax` (`mouDrv`) | `rdx` (candidate) | `rcx` (extension offset) | `rip` |
|---|---|---|---|---|
| `121726-5640-01.dmp` | `ffff80015691fe00` | `ffff9381ce03f000` | `0x98` | `fffff803e7483f14` |
| `121726-5687-01.dmp` | `ffffd20d3dd15bf0` | `fffffffe00000000` | `0xc30` | `fffff804f4323f14` |
| `121726-6062-01.dmp` | `ffffde8cdf69d120` | `ffffffff00000000` | `0x168` | `fffff80711043f14` |

All three crashes share the same call stack shape (`121726-6062-01.dmp` shown):

```
00  fffff506`39ebe868  fffff806`6e88c83a  nt!KeBugCheckEx
01  fffff506`39ebe870  fffff806`6e66211c  nt!MiSystemFault+0x1fd42a
02  fffff506`39ebe970  fffff806`6e827929  nt!MmAccessFault+0x29c
03  fffff506`39ebea90  fffff807`11043f14  nt!KiPageFault+0x369 (TrapFrame @ fffff506`39ebea90)
04  fffff506`39ebec20  00000000`00000000  nvvhci+0x3f14
```

The minidump contains only the current-thread stack trace (stack pages are not retained; `dps` reads zeros), so caller frames before `nvvhci+0x3f14` and local variables (`ext`, device name, depth, accepted candidate) are not available. The current thread is a user-mode thread of `BrasaCheats_Lo` (the loader), so the driver was executing synchronously in `DriverDispatch` → `HandleIoctl` on an IOCTL issued by the loader, not in a DPC/ISR.

Within the current source, `RtcioFindService` can be reached from that path via:

- `IOCTL_RTCIO_PROBE` (`rtcio.c:2123`) or `IOCTL_RTCIO_RESELECT` (`rtcio.c:2289`) → `RtcioDoProbeWork` → `RtcioFindService` (`rtcio.c:1980`), or
- `IOCTL_RTCIO_INJECT` (`rtcio.c:2374`) → `RtcioEnsureInit` → `RtcioFindService` (`rtcio.c:861`).

The minidump does not retain enough of the caller stack to distinguish these, but the loader's startup `PROBE` handshake and the timing at 14:57:28 point to the probe/resolve path being the likely trigger.

### 3.2 Vulnerable source path

`rtcio/rtcio.c` lines 742–784 in the current source (the same line 766 was confirmed from the private PDB of both the 12:17 build and a fresh rebuild of current source):

```c
PDEVICE_OBJECT classCand[4] = {};
LONG classOff[4] = {};
ULONG_PTR svcCand[8] = {};
LONG svcOff[8] = {};
ULONG classCount = 0, svcCount = 0;

if (ext) {
    for (ULONG off = 0; off < 0x2000; off += sizeof(ULONG_PTR)) {
        ULONG_PTR value = 0;
        __try {
            value = *(ULONG_PTR *)((PUCHAR)ext + off);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            continue;
        }
        if (!value || (value & 7)) continue;

        if (classCount < 4) {
            BOOLEAN isClass = FALSE;
            __try {
                PDEVICE_OBJECT candidate = (PDEVICE_OBJECT)value;
                /* FILE_DEVICE_MOUSE is what MouClass uses; accept
                   any device owned by the class driver as well. */
                isClass = (candidate->DriverObject == mouDrv) &&
                    (candidate->DeviceType == FILE_DEVICE_MOUSE ||
                     candidate->DeviceType == FILE_DEVICE_UNKNOWN);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                isClass = FALSE;
            }
            if (isClass) {
                classCand[classCount] = (PDEVICE_OBJECT)value;
                classOff[classCount++] = (LONG)off;
                continue;
            }
        }
        if (svcCount < 8 && mcBase && mcSize &&
            value > (ULONG_PTR)mcBase &&
            value < (ULONG_PTR)mcBase + mcSize) {
            svcCand[svcCount] = value;
            svcOff[svcCount++] = (LONG)off;
        }
    }
}
```

What is happening:

1. `RtcioFindService` opens `\Driver\MouClass` with `ObReferenceObjectByName` (`rtcio.c:698-699`), enumerates its device objects with `IoEnumerateDeviceObjectList` into `mcDevList[32]` (`rtcio.c:711-714`), and for each class device walks attached lower devices up to depth 4 via `IoGetLowerDeviceObject` (`rtcio.c:732-733`).
2. For each lower device it scans `lower->DeviceExtension` as `0x2000` bytes of raw `ULONG_PTR` values (`rtcio.c:749-784`). The only acceptance filter for a class-device candidate is non-zero and 8-byte alignment (`rtcio.c:758`).
3. The accepted `value` is immediately cast to `PDEVICE_OBJECT` and dereferenced at `candidate->DriverObject` (offset `+8`) and `candidate->DeviceType` (offset `+0x48`) to test whether it is the class device (`rtcio.c:762-771`).
4. The dereference is wrapped in `__try/__except`, but as the `0x50` dumps show, `MmAccessFault` sees an invalid kernel/system address and calls `MiSystemFault` → `KeBugCheckEx(0x50)` directly; no exception is dispatched to the `__except` block. The same `__try` therefore gives no protection against an arbitrary aligned value from the extension.

Why the candidates look like data, not `DEVICE_OBJECT`s:

- All three failing candidates are page-aligned (low 12 bits clear), so the `value & 7` check is trivially satisfied.
- `0xffffffff00000000` and `0xfffffffe00000000` are canonical kernel addresses but are not typical pool allocations; they look like pairs of 32-bit values (low dword `0`, high dword `0xffffffff`/`0xfffffffe`, i.e. `-1`/`-2`) or bit masks.
- `0xffff9381ce03f000` is canonical kernel range but has no valid PTE in the dump; it may be a stale/freed pointer or an opaque driver value.
- The different offsets (`0x98`, `0x168`, `0xc30`) across crashes on the same machine are consistent with scanning arbitrary extension content whose layout/content changes with the device stack, power state, or driver version.
- A prior crash on 14 December (`rtcio/DRIVER_REPORT.md`, `121426-5375-01.dmp`, build 4091) reported the same `RtcioFindService+0x274` fault with `ffffd180d9e3f000`, reinforcing that this is deterministic wild-pointer dereferencing of scanned extension data rather than a one-off stale object.

### 3.3 Why `__try/__except` did not contain it

`nt!MmAccessFault` → `nt!MiSystemFault` → `nt!KeBugCheckEx(0x50, ...)` is the expected path for a kernel-mode read of an unmapped address in the system/nonpaged region. Windows documents bugcheck `0x50` as an invalid system-memory reference that must be prevented by validating/probing, not by exception handling. The `__try` in the source only protects against faults that are actually converted to exceptions (for example, a pageable address that can be satisfied, or a user probe pattern); it does not protect against this class of invalid kernel pointer.

### 3.4 Crash timeline correlation

| Local time (UTC-3) | Event / evidence |
|---|---|
| 14 Dec 09:27:53 | Old build `6B1FE0C9` PE timestamp (signed build 4090; backup copy exists) |
| 17 Dec 08:22:55 | `0xE1` crash #1 (`121726-6015-01.dmp`), old build `6B1FE0C9` |
| 17 Dec 12:17:16 | Build `6B23FCFC` produced (build 4096 / ABI 3) |
| 17 Dec 13:01:49 | `0xE1` crash #2 (`121726-5859-01.dmp`), still old build `6B1FE0C9`; dump written 13:02:32 |
| 17 Dec 13:15:55 | `build\stamp.signed.txt` records signing/install of build 4096 (`build\unsigned\rtcio.presign.sys`, SHA-256 `29811E90…`) |
| 17 Dec 14:38:35 | `0x50` crash #1 (`121726-5640-01.dmp`), build `6B23FCFC`, checksum `0x18D4E`; dump written 14:39:05 |
| 17 Dec 14:40:20 | `0x50` crash #2 (`121726-5687-01.dmp`), same build/checksum; dump written 14:40:52 |
| 17 Dec 14:50:12 | Build `6B2420D4` produced (`tools\loader\nvvhci.sys`, SHA-256 `5FA5107B…`, checksum `0x1138F`) |
| 17 Dec 14:51:56 | `loader\BrasaCheats_Loader.exe` rebuilt (SHA-256 `84D1BEF3…`) |
| 17 Dec 14:57:14 / 14:57:28 | `loadercf_trust.log`: TSA root/signer/intermediate SHA-256 OK, trust_install result=OK on both attempts |
| 17 Dec 14:57:28.900 | `0x50` crash #3 (`121726-6062-01.dmp`), build `6B2420D4`; dump written 14:58:00 |

The uptime values confirm a reboot after every crash (`0d 1:36:07` before the 14:38 crash implies boot around 13:02 after the 13:01 `0xE1`; `0d 0:01:18` before the 14:40 crash implies boot after the 14:38 crash; `0d 0:16:40` before the 14:57 crash implies boot after the 14:40 crash). The `0x50` reproduces immediately after the loader's startup/trust step and rebuilds do not change the faulting bytes, so it is reproducible on each boot while the driver is loaded.

---

## 4. Family B — `0xE1` at `nt!IopLoadUnloadDriver` (older build)

### 4.1 Dump evidence

Both dumps show the standard `0xE1` signature:

- `Arg1`: address of the worker routine, `nt!IopLoadUnloadDriver+0` (the SCM/driver load-unload worker).
- `Arg2`: `1` — the IRQL at which the worker routine returned (`APC_LEVEL`; expected `PASSIVE_LEVEL` = 0).
- `Arg3`/`Arg4`: work item context pointer (same value for both, e.g. `fffa601e0caf0b0`).

Stack shape (`121726-6015-01.dmp`; the other is equivalent):

```
nt!KeBugCheckEx
nt!ExpWorkerThread+0x2073aa
nt!PspSystemThreadStartup+0x57
nt!KiStartSystemThread+0x34
```

The loaded `nvvhci.sys` in both dumps is the older 14 Dec build `6B1FE0C9`, checksum `0x156D9` (matching `backup\pre-abi3-tools-loader-nvvhci.sys`, SHA-256 `EF9BCA5E…`, build 4090).

### 4.2 Likely cause: nested fast-mutex release order in old `DriverUnloadDummy`

Earlier disassembly analysis recorded in `rtcio/DRIVER_REPORT.md` (`2026-12-14 crash finding and source mitigation`, lines 74–93) found that the old build's `DriverUnloadDummy` acquired two fast mutexes in the order:

1. `ExTryToAcquireFastMutex(&g_mc_direct_mtx)`
2. `ExTryToAcquireFastMutex(&g_mc_init_mtx)`

but released them in the same order:

1. `ExReleaseFastMutex(&g_mc_direct_mtx)`
2. `ExReleaseFastMutex(&g_mc_init_mtx)`

Fast mutex acquisition raises IRQL to `APC_LEVEL` and stores the prior IRQL in the mutex; release restores the saved IRQL. If both acquisitions succeed from `PASSIVE_LEVEL`:

- acquire direct: saved old IRQL = 0, current IRQL = 1;
- acquire init: saved old IRQL = 1, current IRQL = 1;
- release direct first: restores IRQL = 0;
- release init second: restores IRQL = 1.

The unload routine then returns to `IopLoadUnloadDriver` at `APC_LEVEL`, and the worker-thread framework bugchecks `0xE1` with `Arg2 = 1`. (If only one of the two try-acquires succeeded, the old order would not trigger the bug; the minidump does not retain the try-acquire return values or the target `DRIVER_OBJECT` page, so the exact run cannot be reconstructed from the dump alone.)

The current source explicitly documents and fixes this at `rtcio/rtcio.c:2683-2735`:

```c
/* The ERESOURCE drains active MOVE/IOCTL users. Fast mutexes remain
   try-only because an abandoned owner must not wedge service unload. */
...
const BOOLEAN haveDirect = ExTryToAcquireFastMutex(&g_mc_direct_mtx);
const BOOLEAN haveInit = ExTryToAcquireFastMutex(&g_mc_init_mtx);
...
/*
 * Release nested fast mutexes in reverse acquisition order.
 * Each acquisition saves the prior IRQL in its mutex: releasing
 * direct before init can leave this unload routine at APC_LEVEL.
 */
if (haveInit) ExReleaseFastMutex(&g_mc_init_mtx);
if (haveDirect) ExReleaseFastMutex(&g_mc_direct_mtx);
```

The newer builds (`6B23FCFC`, `6B2420D4`) include this source. No `0xE1` dump exists for those builds in `C:\Windows\Minidump`, but because they crash quickly with `0x50` this does not by itself prove the unload path is fixed on a running system.

### 4.3 Loader-side trigger context

The loader's `stop_service_once()` refuses `SERVICE_CONTROL_STOP` with a log message citing the build-4090 unload `0xE1` (loader.cpp lines ~730–736). However, the install/update migration block still contains a direct stop path for an existing running service:

```c
// loader/loader.cpp lines ~926-945
SC_HANDLE svc_old = OpenServiceW(scm, DRIVER_SERVICE,
    SERVICE_STOP | SERVICE_QUERY_STATUS | DELETE);
...
if (st_old.dwCurrentState == SERVICE_RUNNING) {
    SERVICE_STATUS sstop = {};
    ControlService(svc_old, SERVICE_CONTROL_STOP, &sstop);
```

If the loader attempts to replace a running old driver (for example, moving from build `6B1FE0C9` to a newer build), this branch can stop the old driver and enter the old `DriverUnloadDummy`. The `0xE1` dump at 13:01:49 occurs on the old build `6B1FE0C9` after the 12:17 build was produced; the minidump itself does not record the SCM request, so this loader path is a likely trigger but not proven by the dump. This should be audited before any further install/update attempt.

---

## 5. Open questions / limits of this analysis

1. **No full kernel dump.** `C:\Windows\MEMORY.DMP` is absent; the five files are minidumps containing only registers and limited current-thread stack. The stack before `nvvhci+0x3f14` is not retained and `dps` reads zeros, so the exact caller IOCTL and the device/depth being scanned cannot be recovered from the dumps.
2. **Which lower device and field at offsets `0x98`/`0x168`/`0xc30` produced the failed candidates** is unknown. The values look like non-pointer data in two cases and an unmapped canonical kernel pointer in one; a full dump or live kernel debugger run would identify the device (`!devstack`, `!devobj`, extension owner) and the slot.
3. **Exact line mapping for the crashed binaries** was confirmed by rebuilding the current source with private PDBs and by loading the 12:17 build's private PDB; both resolve RVA `0x3f14` to `RtcioFindService+0x274` and `rtcio.c:766`. The 14:50 build has identical code bytes at that RVA; a matching PDB for the exact signed 14:50 binary would be ideal for independent confirmation.
4. **For the `0xE1` dumps**, the try-acquire results and the unload callback target are not retained in the minidumps; the root cause is inferred from the old build disassembly documented earlier, the fast-mutex IRQL semantics, and the current source's explicit comment about the old release order. Confirming the old build's exact `DriverUnloadDummy` instruction sequence directly from the binary is recommended.
5. **Why the `0xE1` recurred at 13:01** after a new loader/build existed is not recorded in the minidumps; the loader migration stop path above is the main code-level suspect.

---

## 6. Requested specialist work / recommended fixes

### 6.1 Fix the `0x50` root cause (highest priority)

- **Remove the arbitrary device-extension scan in `RtcioFindService`.** The documented architecture for obtaining the MouClass callback is a filter driver handling `IOCTL_INTERNAL_MOUSE_CONNECT`, saving `CONNECT_DATA` (including the `ClassDeviceObject` and `ClassService` callback), and substituting its own connection data (`MouseClassServiceCallback` contract; references recorded in `rtcio/DRIVER_REPORT.md` lines 65–72). Scanning undocumented extension bytes is inherently unsafe across Windows versions, hardware stacks, and power transitions.
- If the scan must remain temporarily as a diagnostic fallback, **do not dereference unknown candidates**:
  - Accept a `classCand` only when the raw slot value equals a `PDEVICE_OBJECT` already known from `IoEnumerateDeviceObjectList`/the walked device stack (those objects are referenced and valid); do not cast arbitrary extension data and dereference it.
  - Keep the service-callback candidate restricted to the port driver image range `[mcBase, mcBase + mcSize)` (already done at `rtcio.c:778-783`) and validate the version/identity before use.
  - Do not treat `__try/__except`, `MmIsAddressValid`, or a simple `>= 0xFFFF800000000000` / alignment check as sufficient: `0xffffffff00000000`, `0xfffffffe00000000`, and `0xffff9381ce03f000` all pass those checks and still fault with `0x50`; an address-validity check does not establish object type, mapping stability, or lifetime.
- Add a guard/diagnostic path if the scanning code remains: log the lower device name/driver, depth, extension offset, and rejected candidate (via ring buffer or debug output) before any dereference, so a future occurrence is attributable without a full dump.

### 6.2 Contain the `0xE1` unload bug

- Keep the reverse fast-mutex release order (`init` then `direct`) and the `ERESOURCE`/`KeEnterCriticalRegion` drain in `DriverUnloadDummy`.
- Audit the loader for any path that can issue `SERVICE_CONTROL_STOP` or otherwise unload the old `6B1FE0C9` build, especially the migration branch in `install_or_update_signed_driver()` (`loader.cpp ~lines 918–958`). Until the old image is gone and the new build is proven, stopping/replacing a running old service should fail closed (require reboot) rather than call `ControlService(..., SERVICE_CONTROL_STOP)`.
- Consider adding an explicit `ASSERT(KeGetCurrentIrql() == PASSIVE_LEVEL)` at the end of `DriverUnloadDummy` (or a debug-build log) and verify with Driver Verifier IRQL checking in a disposable VM after approval.

### 6.3 Verification plan (not performed; requires explicit approval)

1. Build the driver with private symbols and confirm `ln`/`lsa` maps RVA `0x3f14` to `RtcioFindService+0x274`, `rtcio.c:766` for the final signed build; compare exact bytes/hashes.
2. In a disposable Windows VM with snapshot and matching WDK/OS, enable Driver Verifier (Special Pool, Pool Tracking, IRQL checking) and a kernel debugger or full memory dump.
3. Reproduce the loader startup/`PROBE` path and capture a full dump or debugger breakpoint at `RtcioFindService` before the candidate dereference; record `lower` device name, extension owner, depth, and slot offset.
4. Apply the source fix (documented connect path or known-object-only candidate check), rebuild, and run controlled connect/disconnect, sleep/wake, and unload scenarios; confirm no `0x50` and no `0xE1`.
5. Confirm the old build `6B1FE0C9` is not loaded or unloaded by any loader path before testing the fixed build.

---

## Appendix A — Evidence files and reproduction commands

Local analysis artifacts (Windows paths):

- `C:\Windows\Minidump\121726-6015-01.dmp` — `0xE1`, old build `6B1FE0C9`
- `C:\Windows\Minidump\121726-5859-01.dmp` — `0xE1`, old build `6B1FE0C9`
- `C:\Windows\Minidump\121726-5640-01.dmp` — `0x50` at `nvvhci+0x3f14`, build `6B23FCFC`
- `C:\Windows\Minidump\121726-5687-01.dmp` — `0x50` at `nvvhci+0x3f14`, build `6B23FCFC`
- `C:\Windows\Minidump\121726-6062-01.dmp` — `0x50` at `nvvhci+0x3f14`, build `6B2420D4`
- `C:\Users\hook.sys\Desktop\atualizado\BrasaCheats-RobRun\rtcio\rtcio.c` — current source, `RtcioFindService` lines 691–849, `DriverUnloadDummy` lines 2683–2785, `RtcioDoProbeWork` lines 1948–2100, `HandleIoctl` lines 2102–2612
- `C:\Users\hook.sys\Desktop\atualizado\BrasaCheats-RobRun\rtcio\rtcio_abi.h` — `RTCIO_BUILD_ID 4096`, `RTCIO_ABI_VERSION 3`
- `C:\Users\hook.sys\Desktop\atualizado\BrasaCheats-RobRun\rtcio\DRIVER_REPORT.md` — prior 14 Dec `0x50` / `0xE1` findings and Microsoft references
- `C:\Users\hook.sys\Desktop\atualizado\BrasaCheats-RobRun\build\stamp.signed.txt` — 13:15 signing/install record
- `C:\Users\hook.sys\AppData\Local\BrasaCheats\loadercf_trust.log` — 14:57:14 / 14:57:28 trust-install entries
- `C:\Users\hook.sys\Desktop\loader_driver.log` (15 Dec copy) — earlier runtime log; the current `%LOCALAPPDATA%\BrasaCheats\loader_driver.log` is 667 zero bytes, so its 14:57 content is not recoverable.

Tools/commands used (WinDbg `cdb.exe` from the Microsoft.WinDbg store package, `_NT_SYMBOL_PATH` pointing at the local symbol cache + MS symbol server):

```
cdb -z <dump> -c "!analyze -v;lmvm nvvhci;q"
cdb -z <dump> -c ".trap <TrapFrameAddress>;r;q"
cdb -z <dump> -c "!thread;kv 20;r;q"
cdb -z <rtcio.sys with matching PDB> -c "u rtcio+3f0f L8;ln rtcio+3f14;lsa rtcio+3f14;q"
```

Symbol/line resolution:

- 12:17 build (`rob-run-final-20261217\unsigned\rtcio.sys` + its private PDB, stamp `6B23FCFC`): `RtcioFindService+0x274` at RVA `0x3f14`, source line 766 (`isClass = (candidate->DriverObject == mouDrv) &&`).
- Fresh rebuild from current source (15:12, private PDB): same `RtcioFindService+0x274` / `rtcio.c:766`; instruction bytes at RVA `0x3f14`: `48 39 42 08`.
- Same bytes `48 39 42 08` at RVA `0x3f14` in `artifacts\nvvhci.sys`, `tools\loader\nvvhci.sys`, `build\unsigned\rtcio.presign.sys`, and the 12:17 unsigned build.
