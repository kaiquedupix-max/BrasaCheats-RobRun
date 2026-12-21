# RtcIo build artifacts

## Retired deployment image: build 4091 — do not deploy

`rtcio-4091-signed.sys` is the previously deployed signed image from
`rtcio\rtcio.c` and `rtcio\rtcio_abi.h`.

- SHA-256: `62A4FB7184A0A144E6E54FDCE719AB0226EDA5E49C0F7F19992C7F643E246523`
- Bytes: 53,824
- Signature state: **Valid**
- Role: retired deployment payload; `tools\loader\nvvhci.sys` is byte-identical.

The loader embeds this image as resource 110 and requires `GET_VERSION` build
ID 4091 before starting the overlay. The build-4091 TSA root SHA-256 is
`06066029D1BD71516AC6CC6D69522313F8AD6F5D32223B4824103B3953EA9B9D`;
thumbprint `0F96FA2195F8FB00C0FA56DE85E8EF7396166208`. Signing rotates the TSA,
so both pins in `loadercf\trust.cpp` must match `loadercf\assets\tsa-root.cer`.

The 2026-12-14 `0x50` dump resolves with the matching PDB to
`RtcioFindService+0x274` (`rtcio.c:720`), where a value found by scanning a
third-party device extension was dereferenced as a `DEVICE_OBJECT`. Build 4091
also contains the direct queue path based on undocumented MouClass offsets.
Do not load or redistribute this image.

## Source hardening: build 4092 (unsigned, not packaged)

The source now returns `STATUS_NOT_SUPPORTED` for `INJECT`, `QUEUE_CAPACITY`,
`INJECT_BUFFERED`, `INJECT_EX`, and `RESELECT` before either legacy MouClass
path can run. Build ID 4092 prevents a rebuilt image from being mistaken for
the 4091 deployment image.

- Candidate: `rtcio-4092-unsigned.sys` (44,544 bytes)
- SHA-256: `A431C2C6DFBCD9561BBFFFB67C651520C4D289A1CB745CC86F2587268BAC3862`
- Matching symbols: `rtcio.pdb` (build 4092 GUID/age match)
- Signature state: **Unsigned; not for deployment**

This source change has not been signed or embedded; the installed and
loader-embedded 4091 images remain unchanged and unsafe.

The earlier `0xE1` dump's work item follows the unload branch of
`nt!IopLoadUnloadDriver`; the loaded image timestamp/checksum match build 4090.
That image's `DriverUnloadDummy` acquires the direct then init fast mutex but
releases them in the same order. Microsoft requires reverse-order release;
when both try-acquires succeed, the old sequence leaves IRQL at APC_LEVEL,
matching the bugcheck. The dump did not retain the acquisition results or
target driver object, so that conditional is not directly observable.

Build 4092 source fixes the order: release init, then direct. It also disables
both undocumented MouClass input paths as described above.

Build 4091 retains the nonblocking unload protection added in 4090, but
releases `g_mc_direct_mtx` before `g_mc_init_mtx` after acquiring them in the
opposite order. If both try-acquires succeed, this can leave the unload
routine at APC_LEVEL. Build 4092 corrects the LIFO release order:

- `DriverUnloadDummy` uses `ExTryToAcquireFastMutex` for
  `g_mc_direct_mtx` / `g_mc_init_mtx` and skips protected teardown if either
  lock is busy.
- `g_mouse_unloading` makes the PnP notification callback return immediately;
  notification unregistration happens after the mutexes are released.

The stale-queue watchdog and re-selection code are unreachable with the
disabled mouse-input IOCTLs.

## Previous artifacts

`rtcio-4090-signed.sys` is the previous signed image:

- SHA-256: `EF9BCA5EFAA35FC55E117D07E01371951A943FA2EC52BF697D000479CEC42A4E`
- Bytes: 53,312
- Signature state: **Valid**

`rtcio-4089-unsigned.sys` is a previous local WDK output retained for
comparison; it is not embedded by the loader.

Always bump `RTCIO_BUILD_ID` whenever driver bytes change. Reusing a build ID
can make the loader accept an older on-disk image and silently skip the repair.

## Build 4098 candidate — signed

Build 4098 widens direct MouClass discovery from indices 00–15 to a bounded
00–255 scan. This addresses devices that receive higher `PointerClass` indices
after removal/re-enumeration. Exhausted scans now log the searched bound and
final resolution status.

- Signed candidate: `build\driver-4098-signed\rtcio.sys`
- Matching PDB: `build\driver-4098-signed\rtcio.pdb`
- Bytes: 60,360
- SHA-256: `2501D22C9473D23BF93F6EB0C2F051DFE66BD06F49EE2B64F454BCF27B95B9CB`
- Signature state: **Valid**, Kingteller, timestamped by BrasaCheats TSA Fixed
- Unsigned precursor SHA-256: `A64088D3BAB4A3E29BC9953BF13B7280319C737AAAADDFF70C4BD96CF9A9F7AA`

The signed payload is staged at `tools\loader\nvvhci.sys`. The loader source now
expects build 4098; rebuild it to embed this exact signed image.

## Build 4100 candidate - unsigned

Build 4100 preserves a cached direct MouClass route when re-resolution fails,
keeps a concurrently refreshed direct cache instead of overwriting it with a
stale snapshot, and reports direct-only PROBE recovery as success when the
optional callback self-test fails. Queue-full deferral remains distinct from a
confirmed dead context. The overlay no longer waits 650 ms after a locked
target stops producing a valid pick: it immediately checks for an alternate
candidate, switching when one exists and otherwise retaining the lock identity
without steering.

- Candidate: `build\driver-4100-final-unsigned\rtcio.sys`
- Matching PDB: `build\driver-4100-final-unsigned\rtcio.pdb`
- Bytes: 54,784
- SHA-256: `9B073E24781D698ECC6AAD25C8B735713BE9D429F22CC5AB2081E513FABBD51C`
- Signature state: **NotSigned**; not staged in the loader and not deployable
  under the current signing setup
- Signing blocker: the available Kingteller certificate expired on
  2015-08-27. Signing at the current system time fails certificate selection;
  the build was deliberately left unsigned rather than changing the system
  clock or weakening WDAC.

The source and loader target build 4100. Do not replace the currently signed
4099 payload with this unsigned candidate. Rebuild and embed only after an
authorized, currently valid signing certificate is available.

## Build 4103 - signed, deployed with loader 1.0.198

Build 4103 fixes the aimbot outage where every direct injection returned
`STATUS_DATA_ERROR (0xC000003E)` after several minutes of healthy input.

Live ring evidence from build 4102 showed the cached `PointerClass` device
still validating, but the queue snapshot rejecting with reason 9
(`MC_QF_READ_RANGE`): `Write == Base`, `Read == Base + QueueSize` and
`InputCount == 0`. MouClass leaves the read pointer at the end of the buffer
after consuming the final slot; that is the wrapped equivalent of `Base` for
the circular queue, not an invalid pointer. The old check `read >= end`
rejected it, so the driver never wrote another entry and the queue could not
recover until a physical mouse packet moved the read pointer.

Build 4103 accepts `read == end`, normalizes it to `Base` for learning,
stall-detection and write-guard comparisons, and keeps `usedBytes`/`Free`
based on the circular distance. A previously failing session recovered after
a real packet for exactly this reason; the fix lets the aimbot resume without
requiring physical mouse movement.

- Signed candidate: `build\driver-4103-signed\rtcio.sys`
- Matching PDB: `build\driver-4103-unsigned\rtcio.pdb`
- Bytes: 56,776
- SHA-256: `6CE0346DB6C9CD08324C824AFD414B704F8958557157E19AACA3FC0C4D721FDB`
- Signature state: **Valid**, Kingteller, timestamped by BrasaCheats TSA Fixed
- Loader: `1.0.198` (SHA-256
  `519105534326C442B45D3F3281881C7F6A33E4D1712CEC574C0C8A1D27110036`)
- Overlay embedded resource 104 SHA-256:
  `0A2692EADC04E1423A772E8E3D3B61D01FF0EE3EF8A2FA79A3598D2FCFE13AD2`
- Deployment: `/api/version` reports `1.0.198`, version row `id=182`,
  `is_current=1`, published as
  `BrasaCheats_Loader_v1.0.198-1797863330377.exe`.

