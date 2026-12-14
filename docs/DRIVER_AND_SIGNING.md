# ROB RUN driver and signing inventory

## Runtime artifacts

| Path | Bytes | SHA-256 | Source-machine signature state | Role |
|---|---:|---|---|---|
| `tools/loader/nvvhci.sys` | 52,800 | `18405AA744CB449055E4D459F41571CE76FD1C0E372BF79E69B38BCEB74D88B3` | Valid | Current signed RtcIo build-4089 image embedded as loader resource 110. |
| `Assinatura Drivers/nvvhci.sys` | 23,376 | `C7E4BD904036C0D829DF0757C9D4563B3A5B387F8E64D982184E32E63B045C7C` | Valid | Older signed image, not the current loader payload. |
| `Assinatura Drivers/kdrv4mc.sys` | 15,872 | `1F87A1D736B72E7B79CE28FAA80B131FADCDAB9BC73A041E77523F038CD54469` | Not signed | Unsigned build artifact despite filename. |
| `Assinatura Drivers/kdrv4mc_unsigned.sys` | 15,872 | same | Not signed | Explicit unsigned copy. |

Recheck after checkout:

```powershell
Get-AuthenticodeSignature .\tools\loader\nvvhci.sys | Format-List Status,StatusMessage,SignerCertificate
Get-FileHash .\tools\loader\nvvhci.sys -Algorithm SHA256
```

A source-machine `Valid` result does not guarantee every machine accepts the image. The two `nvvhci.sys` files are not interchangeable; the loader embeds the 52,800-byte signed RtcIo build-4089 image.

## Source/protocol

- `drivers/kdrv4-mouclass/driver4mc.c`: current MouClass fork; its WDK build output is unsigned.
- `rtcio/rtcio.c`, `rtcio/rtcio_abi.h`: RtcIo build-4089 source and user/kernel ABI. `rtcio/build.bat` builds an unsigned image; it is not the loader payload.
- `rtcio/probe/rtcio_probe.c`: source for the RtcIo version/queue diagnostic probe.
- `rtcio/probe/rtcio_reselect_probe.c`: live check for `IOCTL_RTCIO_RESELECT` (`0x84D`) — reselect, one buffered move, then the ring must show `RESELECT` (type 7, `x=-1`) followed by `INJECT`.
- `driver/driver.c`: related base driver source/project.
- `shared/kdrv_shared.h`: protocol/build identity, currently `KDRV_BUILD_ID 4089u`.
- `shared/kdrv4mc_shared.h`: mouse/diagnostic packets.
- `loader/loader.rc`: resource 104 overlay, 110 driver, 120–122 public certificates.
- `loadercf/trust.cpp`: certificate-resource and driver-verification implementation.

Package build embeds an existing signed image; it does not recreate its signature.

## Timestamp authority pin

Every signing run mints a fresh TSA root, so the embedded chain is not stable
across builds. `rtcio/sign_kingteller.ps1` writes the new root to
`Assinatura Drivers/tsa_new.cer`; copy it over `loadercf/assets/tsa-root.cer`
and update `kSha256TsaRoot` / `kTsaRootThumbprint` in `loadercf/trust.cpp`
before packaging. `build_loader.bat` refuses to continue when the embedded root
does not match the driver's actual timestamper, which is what catches a missed
update.

## Excluded secrets

Public `.cer` files and `.sys` artifacts are included. Exportable keys/credentials are not: `current_cert.pfx`, `Guangzhou_Kingteller.pfx`, `KEY.txt`, `signtool.exe`, `sign.bat`, and `Assinatura Drivers/AGENTS.md`. A private GitHub repository is not a key vault. The existing signed driver is enough to build the user-mode package; future signing belongs in a protected offline environment. Rotate any key/password that was disclosed.

## Kernel handling

Kernel code can crash or compromise a machine. Use a disposable VM with snapshots and matching Windows/WDK. Do not replace/reload the service while the game is active or bypass the build identity check. The documented loader path uses a signed service and has no kdmapper fallback.
