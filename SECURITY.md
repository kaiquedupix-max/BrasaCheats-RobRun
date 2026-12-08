# Security and secret handling

- Never commit PFX/P12 keys, signing passwords, API credentials, Discord tokens, `.env`, saved account data, or raw memory dumps.
- This private repository is not a vault. Keep signing operations in an offline/protected environment.
- Review the kernel driver and verify hashes/signature before running the loader.
- Keep build ID `4082` consistent across the shared header, RtcIo ABI, signed driver, and loader. Do not start/replace/reload the driver while the game is running.
- A changed game fingerprint must fail closed until its dump/live chain is verified. Do not silence `OFFSETS STALE` by changing only the expected hash.
- If a secret is exposed, rotate it. A later delete does not remove it from Git history.
