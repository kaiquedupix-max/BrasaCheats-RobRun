# ROB RUN driver and signing inventory

## Current offline handoff

| Path | Role | State |
|---|---|---|
| `build/unsigned/rtcio.sys` | Native x64 RtcIo build 4096, ABI 3 | Unsigned; do not install or launch |
| `build/unsigned/rtcio.pdb` | Matching driver symbols | Build output |
| `tools/loader/nvvhci.sys` | Resource-110 staging input | Unsigned build-4096 candidate; not a deployable package |
| `..\backup\pre-abi3-tools-loader-nvvhci.sys` | Previous staged driver | Signed build 4090, preserved for rollback |
| `..\backup\pre-tsa-abi3-BrasaCheats_Loader.exe` | Previous loader paired with the previous SYS | Preserved for rollback |
| `loadercf/assets/tsa-root.cer` | Resource-120 TSA root | New local test root; pinned by `loadercf/trust.cpp` |
| `Assinatura Drivers/tsa/tsa_cert.pem` | Local timestamp leaf | RSA-2048; critical Time Stamping EKU |
| `Assinatura Drivers/tsa/tsa_key.pem` | Local TSA leaf private key | Git-ignored and ACL-restricted; not a code-signing key |
| `Assinatura Drivers/bin/signtool.exe` | Vendorized Windows SDK SignTool | SHA-256 `0D0189AF3356554A462C2A60D0D59F6006B68D743F5C0CC93C530B083706F075` |

The source build and loader identity gate both require build **4096** and ABI **3**.
The new package source is not signed. Never launch it. Rollback requires
restoring the previous loader and its matching previous `.sys` together; the
old root certificate is separately preserved at
`..\backup\pre-tsa-pin-7B8F4703.cer`.

## ABI and transport

- `rtcio/rtcio_abi.h` freezes the 4096-byte `RTCIO_CMD`, IOCTL values, 16-PID
  allowlist, and the ABI-v3 packet layouts. `RTCIO_MOVE_IN` is 40 bytes and
  includes the caller's build ID.
- The driver rejects a mismatched MOVE build ID with
  `STATUS_REVISION_MISMATCH` before acquiring the cache lock.
- `rr_drv_queue_move()` and `rr_drv_drain_results()` are the nonblocking aim
  path. `rr_drv_inject_move()` remains in explicit diagnostics/tests.
- On `STATUS_NOT_FOUND`, the transport queues worker-side `INVALIDATE` then
  identity-checked `PROBE`. Movement remains held only during that recovery;
  successful recovery clears the hold immediately. Failed recovery uses the
  bounded 300 ms transient retry, not a 2-second NOT_FOUND backoff.

## TSA notice

The expected TSA leaf file SHA-256
`C73D3DB2AE53210780725BCF65366BD15B62CAC8D37BCA45EDDCC22AE016059E` and the
named `tsa_server.py`, `tsa_key.pem`, and `tsa_cert.pem` were not found under
`C:\Users\hook.sys`. The replacement local test chain is:

- Root DER SHA-256:
  `BD03882A4F8724306D0001B9417F699C6EDAE7C0F3FDADAB06D20FEE2097FD01`
- Root SHA-1 thumbprint:
  `BAEF4B91199BD6C093B01C02342169BC58CF5E9C`
- Leaf PEM file SHA-256:
  `87D5D57F591A4BF81F254922C38D2CB103BE90EBAD7836B6928DF4E2E8F5644A`
- Leaf DER SHA-256:
  `AEC65FA84DFE1512F3C40DB94699295A4A0E839E78909762BC0631C0E961AE35`
- Leaf SHA-1 thumbprint:
  `3EB6FBBEC7FEFCA80D0BA308026724591318BF4F`

The old TSA root pin (SHA-256
`7B8F470306EAA8B4F956D796AA681007FF5ACA516A2F065C2CB1F11367A304DB`, SHA-1
`2C5D476F5FB8058771123C3C1A761870CE8B4705`) was replaced in the active asset
and compiled trust constants by root SHA-256
`BD03882A4F8724306D0001B9417F699C6EDAE7C0F3FDADAB06D20FEE2097FD01` and SHA-1
`BAEF4B91199BD6C093B01C02342169BC58CF5E9C`. No RFC 3161 service is bundled or running. This local chain is not a
public or approved timestamp authority and does not validate or replace the
expired Kingteller code-signing certificate.

## Operator-only signing

`Assinatura Drivers/sign_and_test.ps1` is plan-only by default. It requires a
currently valid code-signing certificate whose thumbprint matches the loader
pin, an accessible private key, and an approved live RFC 3161 endpoint. When an
authorized operator explicitly supplies `-Execute`, the script signs a
temporary copy, runs kernel-policy verification, backs up the prior staging
payload to `..\backup\`, stages the signed copy at
`tools/loader/nvvhci.sys`, then builds and validates embedded resources. It does
not install/start a service or load the driver.

The currently pinned Kingteller signer expired in 2015 and its private key is
not present, so signing remains blocked. Do not adjust the clock, modify
certificate stores, or use the local TSA test leaf as a production timestamp
authority. See `SIGN_ME.txt` for the exact operator checklist.

## Historical runtime warning

The previous signed build-4090/4091 reports document kernel unload/crash
findings. Offline builds and tests are not runtime validation. Use a disposable
VM and an explicitly approved test plan only after resolving signing, package,
and compatibility checks; this handoff performs no runtime test.
