# RTCIO Driver: Source and Function-by-Function Report

## Scope and method

This report describes the code in `rtcio.c` and the shared interface in
`rtcio_abi.h`. The 2026-12-14 crash finding below is based on the matching
build-4091 PDB and minidump. The source mitigation is an offline change; the
driver has not been loaded or runtime-tested.

## Executive summary

RTCIO is an x64 Windows kernel driver that exposes `\Device\RtcIo` and the DOS
alias `\\.\RtcIo`. Its IOCTL interface provides:

1. Process inspection: query a process image base and loaded modules, read a
   bounded range of process memory, and hash a PE image's `.text` section.
2. Mouse-input IOCTLs remain in the ABI, but build 4092 source rejects all of
   them with `STATUS_NOT_SUPPORTED` before either legacy MouClass path runs.
3. A trace operation: queue a user-mode APC to a target process thread. The
   APC stub calls a caller-supplied function pointer with a prepared
   intersection query, then returns the function's Boolean result and a hit
   point.
4. Diagnostics: report driver build/hash information and a 64 KiB in-memory
   ring log. Queue-capacity inspection is disabled with input injection.

The device ACL grants generic access to `SYSTEM` and built-in Administrators.
All IOCTLs are nevertheless declared `FILE_ANY_ACCESS`; the ACL is therefore
the primary access boundary. The source does not apply its PID allowlist to
every process-oriented operation: the list gates only `IOCTL_RTCIO_READ`.

Several mechanisms depend on undocumented or version-sensitive details:
MouClass device-extension offsets, `CONNECT_DATA` discovery by scanning device
extensions, PEB loader-list layouts, and APC-related declarations. The code
contains pointer and exception checks, but these do not make those layouts
stable across Windows versions.

## 2026-12-14 crash finding and source mitigation

The `121426-5375-01.dmp` triage dump reports bugcheck `0x50` in the loaded
`nvvhci.sys` image at offset `+0x3204`. The image timestamp matches build 4091,
and the matching private PDB resolves the fault to
`RtcioFindService+0x274`, `rtcio.c:720`:

```c
isClass = (candidate->DriverObject == mouDrv) && ...
```

`candidate` came from scanning pointer-sized values across a port driver's
device extension (`rtcio.c:703-708`). The faulting register held
`ffffd180`d9e3f000, and the attempted read was at `candidate + 8`. This
confirms that the scan treated an arbitrary extension value as a live
`DEVICE_OBJECT`; the surrounding `__try` did not contain this occurrence.
Adding an address-validity probe would not establish object type, mapping
stability, or lifetime, so the source fix does not add another pointer check.

Build 4092 source returns `STATUS_NOT_SUPPORTED` for `INJECT`,
`QUEUE_CAPACITY`, `INJECT_BUFFERED`, `INJECT_EX`, and `RESELECT` before any
MouClass discovery or queue access. The old callback scanner and direct-queue
implementation are therefore unreachable through the device IOCTL interface.
The supported architectural replacement would be a filter driver that
captures `CONNECT_DATA` while handling `IOCTL_INTERNAL_MOUSE_CONNECT` and
maintains valid references through teardown; this patch does not implement
that filter.

This is consistent with Microsoft's documented MouClass contract:
[`IOCTL_INTERNAL_MOUSE_CONNECT`](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/kbdmou/ni-kbdmou-ioctl_internal_mouse_connect)
is the connect request where a filter saves the supplied `CONNECT_DATA` and
substitutes its own connection, while
[`MouseClassServiceCallback`](https://learn.microsoft.com/en-us/previous-versions/ff542394(v=vs.85))
is called by the port driver's ISR completion path. Neither document describes
scanning arbitrary device-extension memory or invoking the discovered callback
from a general user-request dispatch routine.

The earlier `121426-5421-01.dmp` is a `0xE1`
(`WORKER_THREAD_RETURNED_AT_BAD_IRQL`) report. Its work item has a non-null
unload context, and the `nt!IopLoadUnloadDriver` disassembly takes the branch
that calls `DriverObject->DriverUnload`. The saved IRQL is 1 (APC_LEVEL), and
the loaded `nvvhci.sys` timestamp/checksum match the signed build-4090 image.

The build-4090 image's `DriverUnloadDummy` disassembly shows it acquiring
`g_mc_direct_mtx` and then `g_mc_init_mtx`, but releasing direct before init.
Microsoft documents that fast-mutex release restores the IRQL saved by that
mutex and that fast mutexes should be released in reverse acquisition order.
If both try-acquires succeeded, the old sequence leaves IRQL at APC_LEVEL,
which exactly matches this bugcheck. The minidump did not retain the try-acquire
results or the target `DRIVER_OBJECT` page, so the conditional execution and
callback target cannot be independently confirmed from the dump.

Build 4092 source now releases init before direct. This fixes the identified
IRQL leak in the source, but remains offline/unverified on a running system.
See Microsoft's
[`ExReleaseFastMutex`](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-exreleasefastmutex)
contract.

The 2026-12-15 minidumps (`121526-5515-01.dmp`, `121526-5468-01.dmp`, and
`121526-5500-01.dmp`) report the same `0xE1` / `nt!IopLoadUnloadDriver` failure
with `IRQL=1` and the signed build-4090 image timestamp/checksum during game
close. The loader's old runtime/cleanup paths requested `SERVICE_CONTROL_STOP`,
which is the direct trigger for that unload. Loader v1.0.108 now refuses
`SERVICE_CONTROL_STOP` everywhere (`stop_service_once()` is a logging no-op),
removes the reboot-prompt states, and on game/loader exit finalizes only the
overlay child and its device handle; the demand-start service stays loaded
until Windows reboots. This is a loader-side mitigation and remains offline
only; it does not repair the signed image.

This is a source-level mitigation only. The signed build-4090 image embedded
in the loader and installed on the machine remains unchanged; it must not be
treated as fixed or safe to run.

## Driver lifecycle and data flow

1. `DriverEntry` accepts the normal Windows driver-entry path, or two
   nonstandard mapped-image paths. The latter validate/find the PE image base
   and call `IoCreateDriver` with `RealInit`.
2. `RealInit` identifies the driver image, computes its `.text` SHA-256, creates
   the secure control device and DOS alias, initializes locks, and registers
   for mouse-interface notifications.
3. `DriverDispatch` completes create/close requests and routes device-control
   requests to `HandleIoctl`. Read/write IRPs and other major functions are not
   implemented.
4. Build 4092 source rejects the legacy mouse-input IOCTLs before callback
   discovery or direct-queue resolution can run.
5. `DriverUnloadDummy` unregisters notifications, releases cached object
   references and registered process references, removes the alias if it still
   points to this device, and deletes the device object.

## Shared ABI and access model

`rtcio_abi.h` defines the IOCTL numbers with `METHOD_BUFFERED` and
`FILE_ANY_ACCESS`. `RTCIO_CMD` is a packed, 4096-byte common request/response
structure. The legacy `RTCIO_INJECT` ABI carries up to 64 relative mouse moves,
but its IOCTL is disabled in build 4092 source. The trace
packet is 100 bytes; its `info` field is used for the first three output
coordinates. Compile-time assertions check the structure sizes and IOCTL
values.

All IOCTLs use the same device ACL created by `IoCreateDeviceSecure`:
`D:P(A;;GA;;;SY)(A;;GA;;;BA)` (SYSTEM and built-in Administrators). There are
no per-IOCTL caller-token checks. `RTCIO_REGISTER_PID` can add up to 16 PIDs to
the allowlist; there is no unregister IOCTL. `IOCTL_RTCIO_READ` checks that
allowlist, but `BASE`, `MODULES`, `HASH_MODULE_TEXT`, and `TRACE` do not.

For the common `RTCIO_CMD` requests, callers should read the packet's
`status` field as well as the IRP completion status. Several validation and
operation failures are recorded in `cmd->status` while `HandleIoctl` itself
still returns `STATUS_SUCCESS`.

### IOCTL reference

| IOCTL | Behavior |
|---|---|
| `PING` | Returns the driver's image base and image size. |
| `READ` | Copies up to 4040 bytes from a registered PID into `cmd.reserved`. |
| `BASE` | Returns the process section/image base. |
| `MODULES` | Walks the target process's PEB loader list and returns module base, size, and truncated name entries. |
| `REGISTER_PID` | Adds or refreshes a PID in the 16-entry read allowlist. |
| `GET_VERSION` | Returns build ID `4092` and the driver's `.text` SHA-256. |
| `HASH_MODULE_TEXT` | Copies a caller-selected target-process image range and hashes its `.text` section. |
| `INJECT` | `STATUS_NOT_SUPPORTED` in build 4092 source; legacy path disabled. |
| `RING_DUMP` | Returns as much as fits of the 64 KiB diagnostic ring. |
| `TRACE` | Queues a user-mode APC that calls the supplied target-process function pointer with an intersection query. |
| `QUEUE_CAPACITY` | `STATUS_NOT_SUPPORTED` in build 4092 source; direct queue inspection disabled. |
| `INJECT_BUFFERED` | `STATUS_NOT_SUPPORTED` in build 4092 source; direct queue writes disabled. |
| `INJECT_EX` | `STATUS_NOT_SUPPORTED` in build 4092 source; diagnostic injection disabled. |
| `RESELECT` | `STATUS_NOT_SUPPORTED` in build 4092 source; cache re-selection disabled with input injection. |

`RTCIO_CMD.op` and `RTCIO_CMD.dst` are not used by the implemented handlers.
The retained legacy mouse-injection code sets `UnitId` to zero, uses
`MOUSE_MOVE_RELATIVE`, and does not set button flags; those paths are
unreachable in build 4092 source.

## Function-by-function explanation

### Allocation, image, and process allowlist helpers

#### `RtcioAllocatePool` — `rtcio.c:112`

Allocates nonpaged pool using `ExAllocatePool2` and the supplied tag. On
success, it atomically increments the driver's live-allocation counter. The
counter is diagnostic rather than a complete inventory of all pool use; it
only tracks allocations made through this helper.

#### `RtcioFreePool` — `rtcio.c:119`

Ignores a null pointer; otherwise frees the tagged allocation and decrements
the counter. Callers are expected to pass a pointer allocated through
`RtcioAllocatePool`.

#### `RtcioLogPoolCount` — `rtcio.c:126`

Reads interrupt time in milliseconds and uses an interlocked timestamp to
limit pool-count logging to roughly once every 30 seconds. Its first call
initializes the timestamp without printing. `DriverDispatch` invokes it for
each request.

#### `RtcioGetImageSize` — `rtcio.c:142`

Validates a mapped x64 PE image's DOS and NT headers, machine type, optional
header type, and plausible `SizeOfImage`. Header reads are protected by
structured exception handling. It writes the validated image size on success;
invalid pointers/headers produce an error status.

#### `RtcioHashImageText` — `rtcio.c:162`

Validates the PE headers and section table, locates a section whose name
begins with `.text`, and verifies its RVA and virtual size fit within the
supplied image size. It uses CNG SHA-256 (`BCrypt*`) to hash those in-memory
bytes and returns a lowercase 64-character hexadecimal digest. Temporary hash
storage uses the pool helpers; CNG handles and storage are released on every
exit path, and the output is cleared on failure.

This expects an already mapped PE image: it hashes the `.text` section at its
virtual address, not a raw on-disk file layout.

#### `IsPidAllowed` — `rtcio.c:240`

Checks whether a numeric PID exists in the fixed allowlist while holding
`g_pid_lock`, then releases the spin lock. It compares only PID values; it
does not compare the stored `PEPROCESS` object with the current process object.

#### `RegisterPid` — `rtcio.c:251`

Looks up and references the process object for the supplied PID. Under the
allowlist spin lock, it either replaces the reference for an existing PID or
adds a new entry if fewer than 16 are present. It releases any replaced
reference, or the newly acquired reference if registration fails, and logs
the result. A full list returns `STATUS_INSUFFICIENT_RESOURCES`.

### APC trace subsystem

#### `TraceApcKernelRoutine` — `rtcio.c:317`

Runs as the queued APC's kernel routine and frees the pool allocation holding
the `KAPC`. The other callback arguments are unused. No APC rundown routine is
provided when the APC is initialized.

#### `RtcioTraceEnsurePage` — `rtcio.c:357`

Requires the caller to hold `g_trace_mutex`. It reuses the cached page when
the numeric PID matches; otherwise it clears the cache fields and attaches to
the target process. It allocates one page of user virtual memory with
`PAGE_EXECUTE_READWRITE`, zeroes it, and copies the position-independent APC
stub to offset `0x100`. It then detaches and caches the page and PID.

When switching PIDs, this routine does not free the previous process's page.
It also keys reuse on PID rather than a referenced process identity, so PID
reuse can leave a stale cached address.

#### `RtcioHandleTrace` — `rtcio.c:396`

Implements `IOCTL_RTCIO_TRACE`. It initializes the response fields and clears
the first three floats of `info`, then validates that `fn_va` is nonzero and
resolves `PsGetNextProcessThread` dynamically. It looks up the target process,
locks the trace subsystem, ensures the APC page, and writes a small argument
record, the caller's `from`/`to` coordinates and flags, and a result buffer
into that process's page.

It allocates a `KAPC`, searches the target's threads for one not terminating,
and queues a **user-mode** APC whose normal routine is the copied stub. That
stub calls `fn_va(iface_va, query_va, result_va)`, stores the low-byte Boolean
return, and sets a completion flag. The kernel routine frees the APC object.
The driver polls for completion for up to 50 ms, sleeping in 500 µs intervals.
On completion it copies the Boolean result and first three intersection
coordinates to the response. Error values are set in `pkt->err`: `1` timeout,
`2` missing function pointer, `3` unavailable thread routine, `4` process
lookup failure, `5` page allocation/setup failure, `6` page write exception,
`7` APC allocation failure, and `8` no APC could be queued. Most such
conditions are reported in the packet while the IOCTL itself returns success.

The function address is supplied by the caller and is not validated against
the target image or a known function signature. The operation therefore
depends on the caller providing a valid user-mode function and compatible
arguments. A timeout does not cancel an already queued APC; a late APC can
observe a page that a later trace operation has reused or overwritten.

The reported `latency_us` calculation appears inconsistent: it subtracts
`qpc0` (the QPC value written through `KeQueryInterruptTimePrecise`'s output
argument) from the function's returned interrupt-time value. Those values use
different time bases, so the resulting latency should not be treated as a
reliable measurement.

### Ring diagnostics

#### `RtcioRingLog` — `rtcio.c:592`

Reserves a ring index under `g_ring_lock`, then writes a fixed 32-byte entry
containing interrupt-time milliseconds, event type, status, and two integer
values into the 64 KiB ring. The ring holds 2048 entries and wraps by index.
The entry write occurs after releasing the lock, and `RING_DUMP` does not
take that lock, so a concurrent dump can observe a partially written or
changing entry.

### MouClass callback discovery and legacy injection setup (unreachable)

Build 4092 source rejects every mouse-input IOCTL before it can call the
helpers in this section. The following describes retained legacy code for
forensic context; it is not an enabled or supported input path.

#### `RtcioFindService` — `rtcio.c:633`

References `\Driver\MouClass`, enumerates up to 16 of its device objects, and
walks down each device stack for up to five lower-device hops. At each hop it
scans the first `0x1000` bytes of the device extension in pointer-sized steps,
looking for a pair interpreted as `CONNECT_DATA`: a MouClass-owned mouse
device pointer and a service routine inside the MouClass image. It also
performs basic button/sample-rate checks and optionally reads a unit ID.

On a match it references and caches the class and port devices, callback
pointer, and unit ID. It logs scan progress and the final result to the ring.
The extension scan is wrapped in exception handling, but the structure
interpretation and offsets are not a documented stable interface.

#### `RtcioEnsureInit` — `rtcio.c:774`

Provides lazy, serialized initialization for callback injection. It returns
immediately once `g_mc_init_done` is set; otherwise it takes
`g_mc_init_mtx`, retries `RtcioFindService`, and sets the flag only on success.
Failure is intentionally not cached, so a later injection can retry after
device arrival or stack changes.

### Direct MouClass queue path (unreachable)

Build 4092 source rejects every mouse-input IOCTL before it can call the
helpers in this section. The following documents the retained legacy
implementation only; its hard-coded offsets are unsupported and must not be
used as a compatibility guarantee.

The following routines use hard-coded x64 offsets for fields in a MouClass
device extension (`0x54` through `0x98`). They inspect the queue and, for
injection, update its ring pointers directly. These offsets are not described
by the public WDK interface.

#### `RtcioIsKernelPointer` — `rtcio.c:823`

Returns true when a pointer is in the expected x64 kernel address range and is
aligned to pointer size. This is a plausibility check, not proof that the
address is mapped or safe to dereference.

#### `RtcioReadQueueStateLocked` — `rtcio.c:829`

Reads the queue base, read/write pointers, byte size, and input count from the
class device extension. The caller must already hold the class queue spin
lock. It validates pointer alignment/ranges, queue sizing, and pointer
distance; derives maximum entries, used entries, and free entries; and logs a
one-time warning if `InputCount` disagrees with pointer-derived usage. Pointer
distance is treated as authoritative. Structured exception handling catches
faulting reads.

#### `RtcioSnapshotQueue` — `rtcio.c:883`

Checks the device and extension, acquires the spin lock at the hard-coded
queue-lock offset, calls `RtcioReadQueueStateLocked`, releases the lock, and
returns whether the snapshot was valid.

#### `RtcioValidateExtension` — `rtcio.c:894`

Checks that the expected extension fields appear address-valid, takes a
validated queue snapshot, then checks that both links in the pending-IRP list
look like aligned kernel pointers. It is used to reject candidate class
devices during discovery. These checks cannot establish that the list or
extension has the expected MouClass semantics.

#### `RtcioResolveDirectLocked` — `rtcio.c:918`

Requires the direct-path mutex. It references `\Driver\MouClass`, then probes
`\Device\PointerClass00` through a bounded index of 255 with
`IoGetDeviceObjectPointer`. For each stack it walks downward to find a device
owned by MouClass whose extension passes `RtcioValidateExtension`. The wider
scan accommodates PointerClass indices that grow after mouse-device
re-enumeration; exhausted scans now also record the final status and bound.

It snapshots the queue, waits 10 ms, and snapshots again; candidates whose
read pointer did not move are rejected as inactive. A successful candidate's
device and file object are retained, its name is cached, and
`g_mc_direct_ok` is set. The routine releases temporary references and returns
the first successful result. Since it waits on each candidate, a full scan can
take noticeable time.

#### `RtcioClearDirectLocked` — `rtcio.c:1008`

Clears the cached direct device, file object, name, and validity flag, then
dereferences the cached objects. The caller is expected to hold
`g_mc_direct_mtx`.

#### `RtcioGetDirectReferences` — `rtcio.c:1020`

Takes the direct-path mutex, applies a pending re-selection request by clearing
the old cache, and calls `RtcioResolveDirectLocked` if there is no usable
cached device. It takes additional object references for the caller, copies
the selected device name if requested, releases the mutex, and returns
success/failure. Callers must release the returned device and file references.

#### `RtcioReadPendingEntry` — `rtcio.c:1043`

Copies one `MOUSE_INPUT_DATA` entry into a pending mouse-read IRP. It checks
the requested read length, maps an MDL when present (or uses the system
buffer), and reports success or a buffer/resource error through
`completionStatus`. It does not complete the IRP itself.

#### `RtcioPollReadPointer` — `rtcio.c:1069`

Takes up to 20 queue snapshots, sleeping 1 ms between them, and returns true
once the queue's read pointer differs from the original pointer. It is used
as a short check that inserted ring entries have been consumed.

#### `RtcioInjectDirectBatch` — `rtcio.c:1083`

Requires `PASSIVE_LEVEL`, a valid device and entry array, and a nonzero request
count. It snapshots queue capacity and limits the batch to the smaller of the
requested count and available slots. For each input it takes the class queue
spin lock and re-reads queue state. If a pending read IRP is available, it
removes at most one such IRP for the batch, clears its cancel routine, and
tries to deliver the entry directly to that read. Otherwise it writes the
entry into the class ring, advances the write pointer, and updates input
count. Any removed IRP is completed after releasing the spin lock.

It reports the number consumed and remaining capacity. If it wrote ring
entries but the read pointer does not advance within the poll window, it logs
at most once per second and marks the cached device for re-selection. Errors
before any entry is consumed are returned; after partial consumption it
returns success with the partial count.

#### `RtcioPnpNotify` — `rtcio.c:1189`

Handles mouse device-interface notifications. The notification payload is
ignored: every callback clears the direct-path cache and, under the callback
initialization mutex, releases cached class/port references and resets lazy
initialization state. The next relevant injection can discover the stack
again.

### Device alias helpers

#### `RtcioAliasTargetsDevice` — `rtcio.c:1215`

Opens the supplied symbolic-link path with `IoGetDeviceObjectPointer`,
compares the resolved device object with the expected object, releases the
file-object reference, and returns the comparison result.

#### `RtcioDeleteAliasIfOwned` — `rtcio.c:1229`

Deletes a symbolic link only if it currently resolves to the expected device.
This avoids deleting an alias that has been replaced or belongs to another
device. It logs the deletion status.

### Initialization and image-base handling

#### `RealInit` — `rtcio.c:1248`

Selects the mapped image base/size if previously discovered, otherwise uses
`DriverObject->DriverStart` and parses its size. It computes the image
`.text` SHA-256, then creates `\Device\RtcIo` with the SYSTEM/Administrators
ACL and `FILE_DEVICE_SECURE_OPEN`. A name collision is treated as an
already-loaded instance.

It installs `DriverDispatch` for create, close, and device-control IRPs,
registers `DriverUnloadDummy`, sets buffered I/O, stores global driver/device
metadata, and initializes the spin locks and fast mutexes. It creates
`\DosDevices\RtcIo`, registers for existing and future mouse-interface
notifications, clears `DO_DEVICE_INITIALIZING`, and logs readiness. Failures
return their status and attempt to remove objects created earlier in setup.

#### `RtcioFindMappedBase` — `rtcio.c:1344`

Rounds `DriverEntry`'s address down to a page boundary and scans backward by
pages for at most `0x40` pages (256 KiB). It looks for valid DOS/NT headers,
an x64 PE optional header, and a plausible image size that contains
`DriverEntry`. On a match it returns the inferred image base and size; if
none is found it logs exhaustion and returns an image-format error.

#### `DriverEntry` — `rtcio.c:1372`

Chooses among three initialization paths:

1. If its first argument is non-null, page-aligned, readable, and begins with
   an MZ header, it treats that argument as a mapped image base, validates
   its PE headers, saves the base/size, and calls `IoCreateDriver` with the
   name `\Driver\RtcIo` and `RealInit`.
2. If either `DriverObject` or `RegistryPath` is null, it calls
   `RtcioFindMappedBase`, then likewise creates a driver object through
   `IoCreateDriver`.
3. Otherwise it follows the normal Windows path and calls
   `RealInit(DriverObject, RegistryPath)`.

The first two branches are nonstandard mapped-driver support paths, as
indicated by the source comments. The report does not infer which loader, if
any, is used in a particular deployment.

### IOCTL handling and dispatch

#### `HandleIoctl` — `rtcio.c:1781`

Implements all device-control operations using the buffered I/O system
buffer. Its first check rejects `INJECT`, `QUEUE_CAPACITY`, `INJECT_BUFFERED`,
`INJECT_EX`, and `RESELECT` with `STATUS_NOT_SUPPORTED` and zero output
information. This happens before any legacy MouClass helper can run. It then
handles the remaining special layouts (`GET_VERSION`, `RING_DUMP`, and
`TRACE`) and requires the common 4096-byte `RTCIO_CMD` for other operations.
`GET_VERSION` requires both input and output lengths even though it overwrites
the buffer with its response.

- **Mouse-input IOCTLs:** all five legacy operations fail closed as described
  above.
- **`GET_VERSION`:** returns structure size, build ID, and cached driver text
  hash.
- **`RING_DUMP`:** returns the ring's valid byte count and copies the portion
  that fits in the output buffer.
- **`TRACE`:** validates packet lengths and delegates to `RtcioHandleTrace`.
- **`PING`:** returns driver image base and size.
- **`READ`:** requires a nonzero PID in the allowlist, a nonzero size no
  larger than `cmd.reserved`, and a plausible user address. It looks up the
  process, copies memory with `MmCopyVirtualMemory` into a temporary nonpaged
  buffer, copies any bytes received into the response, then frees resources.
- **`REGISTER_PID`:** delegates to `RegisterPid`.
- **`BASE`:** looks up the process and obtains its section base through
  `PsGetProcessSectionBaseAddress`.
- **`MODULES`:** attaches to the process, walks the PEB's in-memory-order
  loader list, and fills as many `RTCIO_MOD_ENTRY` records as fit in
  `cmd.reserved`. Names are narrowed to bytes and limited to 63 characters.
- **`HASH_MODULE_TEXT`:** validates a target range (up to `0x20000000`
  bytes), copies it from the target process, and passes the copied PE image
  to `RtcioHashImageText`.
- Unknown codes return `STATUS_INVALID_DEVICE_REQUEST`.

The process-memory and module operations use process references and release
them on the ordinary success/error paths. The PEB walk is performed while
attached to the process and protected against access exceptions, but it does
not lock the target loader list.

#### `DriverDispatch` — `rtcio.c:2173`

Logs pool usage, obtains the current IRP stack location, and switches on the
major function. Create and close complete successfully; device-control
requests are delegated to `HandleIoctl`; all other major functions are
rejected. It writes the returned status and information length into the IRP,
completes the request, and returns the status. The `DeviceObject` parameter
is unused.

#### `DriverUnloadDummy` — `rtcio.c:2196`

Performs unload cleanup only when the supplied driver object equals the
globally stored driver object. It unregisters PnP notifications, clears the
direct queue cache, clears callback discovery state and releases its device
references, then removes all allowlist entries and dereferences their process
objects. Finally, it deletes the DOS alias only if it still targets this
device, deletes the device object, and clears driver metadata and the cached
hash.

It acquires `g_mc_direct_mtx` before `g_mc_init_mtx` and now releases them in
reverse order (`g_mc_init_mtx`, then `g_mc_direct_mtx`). Releasing fast mutexes
in the opposite order can restore IRQL incorrectly when both acquisitions
succeed.

The APC page allocated in a target process is not freed here. This routine
also does not explicitly drain/cancel queued APCs before clearing driver
state.

## External routines and local layout declarations

The following are kernel/system routines or locally declared interfaces, not
driver-defined functions:

- `KeInitializeApc` and `KeInsertQueueApc`: initialize and queue the trace
  APC. Their declarations are supplied locally because the source says the
  selected public WDK headers omit them.
- `PsGetNextProcessThread`: resolved dynamically for thread enumeration.
- `PsGetProcessSectionBaseAddress` and `PsGetProcessPeb`: locally declared
  process accessors used by `BASE` and `MODULES`.
- `ObReferenceObjectByName`: locally declared to reference `\Driver\MouClass`.
- `MmCopyVirtualMemory`, `PsLookupProcessByProcessId`,
  `KeStackAttachProcess`, `ZwAllocateVirtualMemory`, and the other WDK calls:
  provide process lookup/copy, address-space attachment, allocation,
  synchronization, and IRP operations.

`K_PEB`, `K_PEB_LDR_DATA`, and `K_LDR_DATA_TABLE_ENTRY` are local partial
layout declarations used to walk the process loader list. They are not a
complete or version-independent public ABI.

## Notable implementation limitations

1. **Version dependence:** The direct queue path depends on fixed offsets in
   MouClass extensions. Callback discovery also scans opaque device-extension
   bytes for a presumed `CONNECT_DATA` pair. A Windows update or a different
   device stack can invalidate these assumptions.
2. **Allowlist scope and PID reuse:** Only `READ` consults the allowlist.
   `IsPidAllowed` compares numeric PIDs, while entries retain process
   references but do not compare object identity during authorization. PID
   reuse can therefore make a stale numeric entry authorize a different
   process for `READ`.
3. **Unserialized diagnostics:** Ring reservation is synchronized, but entry
   writes and dumps are not protected by a common lock; snapshots can be
   inconsistent under concurrent logging.
4. **Trace lifetime and timing:** A timeout leaves an already queued APC
   alive; the executable page is not freed when changing PIDs or unloading;
   PID-only page reuse can become stale; and the latency calculation mixes
   interrupt-time and QPC values.
5. **PEB/module snapshot:** The loader list can change while `MODULES` walks
   it. The code catches access exceptions but does not make the list snapshot
   atomic.
6. **Common IOCTL status:** For several `RTCIO_CMD` operations, the packet's
   `status` is the operation result, while the IRP status may remain success.
   A client that checks only the IRP status can misread failures.
7. **Initialization cleanup:** The normal control device is restricted to
   SYSTEM and Administrators, but all IOCTL definitions use
   `FILE_ANY_ACCESS`; no distinct authorization is applied per operation.

## Build script notes

`build.bat` locates a Visual Studio environment and a Windows Kit/WDK include
and library directory, compiles `rtcio.c` for AMD64, and links an unsigned SYS
plus PDB. It uses `/GS-`, `/DRIVER`, `/SUBSYSTEM:NATIVE`, `/NODEFAULTLIB`, and
`/INTEGRITYCHECK`; it has no signing step. The 2026-12-17 handoff build passed
with the installed VS x64 toolchain and WDK NuGet package. Validated outputs
are listed in the root `build/stamp.txt`; older `x64\Release` files were
preserved and are not the handoff build.
