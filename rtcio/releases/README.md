# RtcIo build artifacts

`rtcio-4089-unsigned.sys` is the latest local WDK output from `rtcio\rtcio.c`
and `rtcio\rtcio_abi.h` (build identity 4089).

- SHA-256: `5CA6D4ED946D522902688CC6EDBD1F46AD98AB7222CEA4666A7A96045BB4D659`
- Signature state: **unsigned**
- Role: development/build comparison only; it is not embedded by the loader.

The loader embeds the signed build-4089 image at `tools\loader\nvvhci.sys`
(SHA-256 `18405AA744CB449055E4D459F41571CE76FD1C0E372BF79E69B38BCEB74D88B3`,
52,800 bytes, Authenticode `Valid`). Signing rotates the timestamp authority,
so that image's TSA root is pinned in `loadercf\assets\tsa-root.cer` and in the
two digests compiled into `loadercf\trust.cpp`; re-signing requires updating
both or the build guard stops the package.

Build 4089 changed two things in the mouse path:

- A queue write that is never consumed is now treated as a fault. After 150 ms
  the driver clears `g_mc_ring_pending_since_ms`, raises `g_mc_reselect_pending`,
  and drops the cached class device; retries back off 2 s → 4 s → 8 s → 16 s →
  32 s and reset on the first consumed entry.
- `IOCTL_RTCIO_RESELECT` (`0x84D`) lets the client force the same reset.

The unscheduled build-ID reuse that produced this release is worth remembering:
two different images both reported build 4088 in an earlier cycle, and because
the loader compares build IDs before installing, the second (fixed) image was
never copied and the repair looked ineffective. Bump the build ID whenever the
driver bytes change.
