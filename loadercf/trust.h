#pragma once
#include <windows.h>

// Optional progress hook: lets the loader narrate what the trust install is
// doing (certificate by certificate, signature check) on its loading screen.
typedef void (*trust_stage_log_fn)(const char *line);
void trust_set_stage_logger(trust_stage_log_fn fn);

// Install the embedded trust chain (TSA root, signer, intermediate) into the
// local machine certificate stores.  Idempotent: skips certs already present.
// Returns true when every cert is in its target store.
bool trust_install(void);

// Install every CA certificate embedded in the signed driver's PKCS#7 blob
// (VeriSign Class 3 Code Signing 2010 CA, G5 cross-certificate) into the local
// machine CA store.  The leaf/signer is skipped - trust_install() owns it.
// Keeps a pristine machine independent of pre-populated stores and network.
// Returns true when the blob was parsed and every CA cert is present.
bool trust_install_chain_from_image(const wchar_t *path);

// Verify the on-disk driver file at |sys_path| using WinVerifyTrust and pin
// the signer thumbprint.  Populates |out_msg| (up to |msg_len|) with a
// human-readable status on failure.
// Returns true only when the signature chain validates and the signer matches.
bool trust_verify(const wchar_t *sys_path, char *out_msg, size_t msg_len);

// Remove exactly the thumbprints installed by trust_install().
// Called from the bypass-analysis cleanup flow.
void trust_remove(void);
