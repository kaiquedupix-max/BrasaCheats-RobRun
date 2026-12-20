# Security and secret handling

- Never commit PFX/P12 keys, signing passwords, API credentials, Discord tokens, `.env`, saved account data, or raw memory dumps.
- This private repository is not a vault. Keep signing operations in an offline/protected environment.
- Do not run this unsigned handoff. Before any separately authorized future runtime, review the driver and verify its hashes and signature.
- Keep RtcIo build ID `4096` and ABI v3 consistent across `rtcio/rtcio_abi.h`, `overlay-source/rr_mem.c`, the loader gate, and the unsigned candidate. This handoff has no deployable signed driver. Do not launch or install it, and never start/replace/reload a driver while the game is running.
- A changed game fingerprint must fail closed until its dump/live chain is verified. Do not silence `OFFSETS STALE` by changing only the expected hash.
- If a secret is exposed, rotate it. A later delete does not remove it from Git history.
