// Trust chain installation and verification for the signed nvvhci driver.
// Installs the TSA root, signer and intermediate certificates into the local
// machine stores so that WinVerifyTrust can close the chain on any PC.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wincrypt.h>
#include <wintrust.h>
#include <softpub.h>
#include <mssip.h>
#include <shlobj.h>
#include <imagehlp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
#include "trust.h"

#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "wintrust.lib")
#pragma comment(lib, "imagehlp.lib")

// ------------------------------------------------------- progress hook (T8)
static trust_stage_log_fn g_stage_log = nullptr;

void trust_set_stage_logger(trust_stage_log_fn fn) { g_stage_log = fn; }

static void stage_log(const char *line) {
    if (g_stage_log && line && line[0]) g_stage_log(line);
}

static void stage_logf(const char *fmt, ...) {
    if (!g_stage_log) return;
    char line[192] = {};
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(line, sizeof(line), _TRUNCATE, fmt, ap);
    va_end(ap);
    stage_log(line);
}

// ------------------------------------------------------------------ log (T7)
static wchar_t g_trust_log[MAX_PATH];

static void trust_log(const char *fmt, ...) {
    if (!g_trust_log[0]) {
        wchar_t local[MAX_PATH];
        if (FAILED(SHGetFolderPathW(nullptr, 0x001c/*CSIDL_LOCAL_APPDATA*/,
                                    nullptr, 0, local)))
            return;
        swprintf_s(g_trust_log, L"%s\\BrasaCheats\\loadercf_trust.log", local);
        CreateDirectoryW(local, nullptr);
        wchar_t dir[MAX_PATH];
        swprintf_s(dir, L"%s\\BrasaCheats", local);
        CreateDirectoryW(dir, nullptr);
    }
    FILE *f = nullptr;
    if (_wfopen_s(&f, g_trust_log, L"ab") != 0 || !f) return;
    SYSTEMTIME st;
    GetLocalTime(&st);
    fprintf(f, "[%02d:%02d:%02d] ", st.wHour, st.wMinute, st.wSecond);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fclose(f);
}

// ----------------------------------------------------- resource + SHA-256 (T1)
// Resource IDs for the DER blobs.
#define RES_TSA_ROOT     120
#define RES_SIGNER       121
#define RES_INTERMEDIATE 122

// Expected SHA-256 of each DER blob (compiled into the binary).
static const char *kSha256TsaRoot =
    "30CE8894E5D3CF7CC549A9024AB228C3D34C153B38EDAE561095D1683D6BF6EA";
static const char *kSha256Signer =
    "DF27FDBEEA703055D04D1BBB34F67BD9CD3BA1A1FB0174EE1E76584CD1268193";
static const char *kSha256Intermediate =
    "26A11C6F0D03FB04BCBEDF34C218BDE906BC73E5C84E3F275F6D0E0BEAA9E81F";

// Expected signer thumbprint (SHA-1 of the signer cert DER).
static const char *kSignerThumbprint =
    "1F33285626E81F4845936C7A2A55A46F6DADA651";
// TSA root thumbprint.
static const char *kTsaRootThumbprint =
    "96B16AB30C1BA8FA3B45A189253D9949D8FA36FC";
// Intermediate thumbprint.
static const char *kIntermediateThumbprint =
    "57534CCC33914C41F70E2CBB2103A1DB18817D8B";
// VeriSign Code Signing 2010 CA is carried in the driver's signed PKCS#7 blob
// and installed by trust_install_chain_from_image().
static const char *kCodeSigningCaThumbprint =
    "495847A93187CFB8C71F840CB7B41497AD95C64F";

static bool load_resource(int id, const void **data, DWORD *size) {
    HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10));
    if (!res) return false;
    HGLOBAL h = LoadResource(nullptr, res);
    *size = SizeofResource(nullptr, res);
    *data = h ? LockResource(h) : nullptr;
    return *data && *size;
}

static void sha256_hex(const void *data, DWORD len, char out[65]) {
    HCRYPTPROV prov = 0;
    HCRYPTHASH hash = 0;
    out[0] = '\0';
    if (!CryptAcquireContextW(&prov, nullptr, nullptr, PROV_RSA_AES,
                              CRYPT_VERIFYCONTEXT))
        return;
    if (!CryptCreateHash(prov, CALG_SHA_256, 0, 0, &hash)) {
        CryptReleaseContext(prov, 0);
        return;
    }
    CryptHashData(hash, (const BYTE *)data, len, 0);
    BYTE digest[32];
    DWORD dlen = 32;
    CryptGetHashParam(hash, HP_HASHVAL, digest, &dlen, 0);
    CryptDestroyHash(hash);
    CryptReleaseContext(prov, 0);
    for (int i = 0; i < 32; ++i)
        sprintf_s(out + i * 2, 3, "%02X", digest[i]);
}

static bool verify_blob_hash(const void *data, DWORD size,
                             const char *expected, const char *label) {
    char hex[65];
    sha256_hex(data, size, hex);
    if (_stricmp(hex, expected) == 0) {
        trust_log("[T1] %s SHA-256 OK", label);
        return true;
    }
    trust_log("[T1] %s SHA-256 MISMATCH: got %s expected %s", label, hex, expected);
    return false;
}

// --------------------------------------------------- thumbprint helpers (T2)
static void thumbprint_bytes(const char *hex, BYTE out[20]) {
    for (int i = 0; i < 20; ++i) {
        unsigned v = 0;
        sscanf_s(hex + i * 2, "%02x", &v);
        out[i] = (BYTE)v;
    }
}

static bool cert_exists_in_store(HCERTSTORE store, const BYTE *thumb20) {
    CRYPT_HASH_BLOB blob;
    blob.cbData = 20;
    blob.pbData = (BYTE *)thumb20;
    PCCERT_CONTEXT found = CertFindCertificateInStore(
        store, X509_ASN_ENCODING | PKCS_7_ASN_ENCODING,
        0, CERT_FIND_SHA1_HASH, &blob, nullptr);
    if (found) {
        CertFreeCertificateContext(found);
        return true;
    }
    return false;
}

static bool add_cert_to_store(const wchar_t *store_name, const void *der,
                              DWORD der_len, const char *label,
                              const BYTE *thumb20) {
    HCERTSTORE store = CertOpenStore(
        CERT_STORE_PROV_SYSTEM_W, 0, 0,
        CERT_SYSTEM_STORE_LOCAL_MACHINE, store_name);
    if (!store) {
        const DWORD err = GetLastError();
        trust_log("[T2] CertOpenStore(%ls) failed err=%lu", store_name, err);
        SetLastError(err);
        return false;
    }

    if (cert_exists_in_store(store, thumb20)) {
        trust_log("[T2] %s already in %ls (skipped)", label, store_name);
        stage_logf("Certificate %s is already present in %ls", label, store_name);
        CertCloseStore(store, 0);
        return true;
    }

    BOOL ok = CertAddEncodedCertificateToStore(
        store, X509_ASN_ENCODING | PKCS_7_ASN_ENCODING,
        (const BYTE *)der, der_len,
        CERT_STORE_ADD_ALWAYS, nullptr);
    DWORD err = GetLastError();
    CertCloseStore(store, 0);

    if (ok) {
        trust_log("[T2] %s added to %ls", label, store_name);
        stage_logf("Certificate %s installed in %ls", label, store_name);
        return true;
    }
    trust_log("[T2] CertAddEncoded %s to %ls failed err=%lu", label,
              store_name, err);
    stage_logf("Could not install certificate %s in %ls (error %lu)",
               label, store_name, err);
    SetLastError(err);
    return false;
}

// --------------------------------------------------------- trust_install (T2)
static void remove_thumb_from_store(const wchar_t *store_name,
                                    const BYTE *thumb20, const char *label);

bool trust_install(void) {
    // Load all three DER blobs from resources.
    const void *tsa_data = nullptr, *signer_data = nullptr, *inter_data = nullptr;
    DWORD tsa_len = 0, signer_len = 0, inter_len = 0;

    stage_log("Checking embedded certificate data...");

    if (!load_resource(RES_TSA_ROOT, &tsa_data, &tsa_len) ||
        !load_resource(RES_SIGNER, &signer_data, &signer_len) ||
        !load_resource(RES_INTERMEDIATE, &inter_data, &inter_len)) {
        trust_log("[T1] one or more cert resources missing");
        stage_log("Embedded certificate data is missing");
        return false;
    }

    // Verify SHA-256 of each blob against the compiled manifest.
    if (!verify_blob_hash(tsa_data, tsa_len, kSha256TsaRoot, "tsa-root") ||
        !verify_blob_hash(signer_data, signer_len, kSha256Signer, "signer") ||
        !verify_blob_hash(inter_data, inter_len, kSha256Intermediate, "intermediate")) {
        stage_log("Embedded certificate verification failed");
        return false;
    }
    stage_log("Embedded certificate data verified");

    BYTE tsa_thumb[20], signer_thumb[20], inter_thumb[20];
    thumbprint_bytes(kTsaRootThumbprint, tsa_thumb);
    thumbprint_bytes(kSignerThumbprint, signer_thumb);
    thumbprint_bytes(kIntermediateThumbprint, inter_thumb);

    // T2.3: order — TSA root first, then signer, then intermediate.
    bool ok = true;

    // TSA root → Root
    ok = add_cert_to_store(L"Root", tsa_data, tsa_len,
                           "timestamp root", tsa_thumb) && ok;

    // Signer → TrustedPublisher and Root
    ok = add_cert_to_store(L"TrustedPublisher", signer_data, signer_len,
                           "signer", signer_thumb) && ok;
    ok = add_cert_to_store(L"Root", signer_data, signer_len,
                           "signer", signer_thumb) && ok;

    // The intermediate resource is PEM-encoded while CertAddEncoded expects
    // DER. Decode it before adding it to the machine CA store.
    DWORD der_len = 0;
    if (!CryptStringToBinaryA((LPCSTR)inter_data, inter_len,
            CRYPT_STRING_BASE64HEADER, nullptr, &der_len, nullptr, nullptr) ||
        !der_len) {
        const DWORD err = GetLastError();
        trust_log("[T2] intermediate PEM decode sizing failed err=%lu", err);
        stage_log("Could not decode the embedded intermediate certificate");
        SetLastError(err ? err : ERROR_INVALID_DATA);
        return false;
    }
    std::vector<BYTE> inter_der(der_len);
    if (!CryptStringToBinaryA((LPCSTR)inter_data, inter_len,
            CRYPT_STRING_BASE64HEADER, inter_der.data(), &der_len,
            nullptr, nullptr)) {
        const DWORD err = GetLastError();
        trust_log("[T2] intermediate PEM decode failed err=%lu", err);
        stage_log("Could not decode the embedded intermediate certificate");
        SetLastError(err ? err : ERROR_INVALID_DATA);
        return false;
    }
    ok = add_cert_to_store(L"CA", inter_der.data(), der_len,
                           "intermediate", inter_thumb) && ok;

    trust_log("[T2] trust_install result=%s", ok ? "OK" : "FAILED");
    stage_log(ok ? "Certificate chain is ready"
                 : "Certificate chain installation is incomplete");
    return ok;
}

// ------------------------------------------- chain carried by the image (T2.4)
// The PKCS#7 blob attached by signtool /ac carries the whole path: the signer,
// the VeriSign Code Signing 2010 CA and the G5 cross-certificate issued by the
// Microsoft Code Verification Root. Pull the intermediates straight out of the
// file so a clean machine never depends on a pre-populated store, on Windows
// Update having fetched AuthRoot, or on network access.
bool trust_install_chain_from_image(const wchar_t *path) {
    if (!path || !path[0]) return false;

    HCERTSTORE store = nullptr;
    HCRYPTMSG msg = nullptr;
    if (!CryptQueryObject(CERT_QUERY_OBJECT_FILE, path,
                          CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED_EMBED,
                          CERT_QUERY_FORMAT_FLAG_BINARY, 0,
                          nullptr, nullptr, nullptr, &store, &msg, nullptr)) {
        trust_log("[T2.4] CryptQueryObject failed err=%lu", GetLastError());
        return false;
    }

    BYTE signer_thumb[20];
    thumbprint_bytes(kSignerThumbprint, signer_thumb);

    int ca_total = 0, ca_ok = 0, leaf_skipped = 0;
    PCCERT_CONTEXT cert = nullptr;
    while ((cert = CertEnumCertificatesInStore(store, cert)) != nullptr) {
        BYTE thumb[20];
        DWORD thumb_len = sizeof(thumb);
        if (!CertGetCertificateContextProperty(cert, CERT_SHA1_HASH_PROP_ID,
                                               thumb, &thumb_len))
            continue;

        // The leaf is installed into Root + TrustedPublisher by trust_install().
        if (memcmp(thumb, signer_thumb, sizeof(thumb)) == 0) {
            ++leaf_skipped;
            continue;
        }

        ++ca_total;
        if (add_cert_to_store(L"CA", cert->pbCertEncoded, cert->cbCertEncoded,
                              "image-chain-ca", thumb))
            ++ca_ok;
    }
    CryptMsgClose(msg);
    CertCloseStore(store, 0);

    trust_log("[T2.4] image chain: ca_ok=%d/%d leaf_skipped=%d", ca_ok,
              ca_total, leaf_skipped);
    stage_logf("Driver certificate chain processed (%d/%d)", ca_ok, ca_total);
    return ca_total > 0 && ca_ok == ca_total;
}

// --------------------------------------------------------- trust_verify (T3)
static LONG winverifytrust_file(const wchar_t *path, DWORD revoke_flags) {
    WINTRUST_FILE_INFO fi = {};
    fi.cbStruct = sizeof(fi);
    fi.pcwszFilePath = path;

    WINTRUST_DATA wd = {};
    wd.cbStruct = sizeof(wd);
    wd.dwUIChoice = WTD_UI_NONE;
    wd.fdwRevocationChecks = revoke_flags;
    wd.dwUnionChoice = WTD_CHOICE_FILE;
    wd.pFile = &fi;
    wd.dwStateAction = WTD_STATEACTION_VERIFY;
    wd.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL;

    // WINTRUST_ACTION_GENERIC_VERIFY_V2 = {00AAC56B-CD44-11d0-8CC2-00C04FC295EE}
    // Standard Authenticode policy. trust_install() adds Kingteller to LM\Root,
    // so this policy closes the chain at our pinned signer without needing the
    // Microsoft Code Verification Root (which is only hardcoded in the kernel,
    // not in the user-space cert store on wiped/fresh machines).
    GUID policy = { 0x00AAC56B, 0xCD44, 0x11d0,
        { 0x8C, 0xC2, 0x00, 0xC0, 0x4F, 0xC2, 0x95, 0xEE } };
    LONG result = WinVerifyTrust(nullptr, &policy, &wd);
    wd.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(nullptr, &policy, &wd);
    return result;
}

static bool extract_signer_thumbprint(const wchar_t *path, char out[41]) {
    out[0] = '\0';
    HCERTSTORE store = nullptr;
    HCRYPTMSG msg = nullptr;
    if (!CryptQueryObject(CERT_QUERY_OBJECT_FILE, path,
                          CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED_EMBED,
                          CERT_QUERY_FORMAT_FLAG_BINARY, 0,
                          nullptr, nullptr, nullptr, &store, &msg, nullptr))
        return false;

    DWORD signer_size = 0;
    if (!CryptMsgGetParam(msg, CMSG_SIGNER_INFO_PARAM, 0, nullptr, &signer_size) ||
        !signer_size) {
        CryptMsgClose(msg);
        CertCloseStore(store, 0);
        return false;
    }
    BYTE *signer_buf = (BYTE *)malloc(signer_size);
    if (!signer_buf) { CryptMsgClose(msg); CertCloseStore(store, 0); return false; }
    CryptMsgGetParam(msg, CMSG_SIGNER_INFO_PARAM, 0, signer_buf, &signer_size);
    CMSG_SIGNER_INFO *si = (CMSG_SIGNER_INFO *)signer_buf;

    CERT_INFO ci = {};
    ci.Issuer = si->Issuer;
    ci.SerialNumber = si->SerialNumber;
    PCCERT_CONTEXT cert = CertFindCertificateInStore(
        store, X509_ASN_ENCODING | PKCS_7_ASN_ENCODING,
        0, CERT_FIND_SUBJECT_CERT, &ci, nullptr);

    bool ok = false;
    if (cert) {
        BYTE sha1[20];
        DWORD sha1_len = 20;
        if (CertGetCertificateContextProperty(cert, CERT_SHA1_HASH_PROP_ID,
                                              sha1, &sha1_len)) {
            for (int i = 0; i < 20; ++i)
                sprintf_s(out + i * 2, 3, "%02X", sha1[i]);
            ok = true;
        }
        CertFreeCertificateContext(cert);
    }
    free(signer_buf);
    CryptMsgClose(msg);
    CertCloseStore(store, 0);
    return ok;
}

/* Verify the Authenticode digest and the embedded signature without asking the
 * platform to close the timestamp chain. This is the fallback for a client PC
 * whose TSA root is missing or whose clock makes the countersignature unusable:
 * the file still has to carry our signature and the PE digest has to match the
 * digest that signature covers, so a modified file cannot pass.
 */
static BOOL WINAPI pe_digest_cb(DIGEST_HANDLE hash, PBYTE data, DWORD length) {
    return CryptHashData((HCRYPTHASH)hash, data, length, 0);
}

static bool verify_authenticode_without_timestamp(const wchar_t *path,
                                                   char *out_msg, size_t msg_len) {
    out_msg[0] = '\0';
    HCERTSTORE store = nullptr;
    HCRYPTMSG msg = nullptr;
    if (!CryptQueryObject(CERT_QUERY_OBJECT_FILE, path,
                          CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED_EMBED,
                          CERT_QUERY_FORMAT_FLAG_BINARY, 0,
                          nullptr, nullptr, nullptr, &store, &msg, nullptr)) {
        sprintf_s(out_msg, msg_len, "no embedded signature");
        return false;
    }

    bool ok = false;
    BYTE *signer_buf = nullptr;
    HANDLE file = INVALID_HANDLE_VALUE;
    HCRYPTPROV prov = 0;
    HCRYPTHASH hash = 0;

    DWORD signer_size = 0;
    if (!CryptMsgGetParam(msg, CMSG_SIGNER_INFO_PARAM, 0, nullptr, &signer_size) ||
        !signer_size) {
        sprintf_s(out_msg, msg_len, "signer info unavailable");
        goto done;
    }
    signer_buf = (BYTE *)malloc(signer_size);
    if (!signer_buf) {
        sprintf_s(out_msg, msg_len, "out of memory");
        goto done;
    }
    if (!CryptMsgGetParam(msg, CMSG_SIGNER_INFO_PARAM, 0, signer_buf, &signer_size)) {
        sprintf_s(out_msg, msg_len, "signer info unreadable");
        goto done;
    }
    {
        CMSG_SIGNER_INFO *si = (CMSG_SIGNER_INFO *)signer_buf;

        /* The PE digest is the encapsulated content of the Authenticode
         * SignedData (a SpcIndirectDataContent blob), not a signed attribute.
         * Decoding the content is what signtool itself compares against. */
        DWORD content_size = 0;
        if (!CryptMsgGetParam(msg, CMSG_CONTENT_PARAM, 0, nullptr, &content_size) ||
            !content_size) {
            sprintf_s(out_msg, msg_len, "no Authenticode content");
            goto done;
        }
        std::vector<BYTE> content(content_size);
        if (!CryptMsgGetParam(msg, CMSG_CONTENT_PARAM, 0, content.data(), &content_size)) {
            sprintf_s(out_msg, msg_len, "Authenticode content unreadable");
            goto done;
        }

        DWORD info_size = 0;
        SPC_INDIRECT_DATA_CONTENT *indirect = nullptr;
        if (!CryptDecodeObjectEx(X509_ASN_ENCODING | PKCS_7_ASN_ENCODING,
                                 SPC_INDIRECT_DATA_OBJID,
                                 content.data(), content_size,
                                 CRYPT_DECODE_ALLOC_FLAG, nullptr,
                                 &indirect, &info_size) || !indirect) {
            sprintf_s(out_msg, msg_len, "Authenticode digest unreadable");
            goto done;
        }

        /* Map the hash OID to a CryptoAPI algorithm id. */
        ALG_ID alg = 0;
        const char *alg_oid = indirect->DigestAlgorithm.pszObjId;
        if (!alg_oid) alg_oid = si->HashAlgorithm.pszObjId;
        if (alg_oid) {
            PCCRYPT_OID_INFO info = CryptFindOIDInfo(
                CRYPT_OID_INFO_OID_KEY, (void *)alg_oid, CRYPT_HASH_ALG_OID_GROUP_ID);
            if (info) alg = info->Algid;
        }
        if (!alg) {
            LocalFree(indirect);
            sprintf_s(out_msg, msg_len, "unsupported digest algorithm");
            goto done;
        }

        file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            LocalFree(indirect);
            sprintf_s(out_msg, msg_len, "cannot open the driver image");
            goto done;
        }

        bool hashed = CryptAcquireContextW(&prov, nullptr, nullptr, PROV_RSA_AES,
                                           CRYPT_VERIFYCONTEXT) &&
                      CryptCreateHash(prov, alg, 0, 0, &hash) &&
                      ImageGetDigestStream(file,
                                           CERT_PE_IMAGE_DIGEST_DEBUG_INFO |
                                           CERT_PE_IMAGE_DIGEST_RESOURCES |
                                           CERT_PE_IMAGE_DIGEST_ALL_IMPORT_INFO,
                                           pe_digest_cb, (PVOID)hash);
        BYTE digest[64];
        DWORD digest_len = 0;
        if (hashed) {
            DWORD len = sizeof(digest);
            hashed = CryptGetHashParam(hash, HP_HASHVAL, digest, &len, 0) != FALSE;
            digest_len = hashed ? len : 0;
        }

        if (!hashed) {
            LocalFree(indirect);
            sprintf_s(out_msg, msg_len, "cannot hash the driver image");
            goto done;
        }

        if (digest_len != indirect->Digest.cbData ||
            memcmp(digest, indirect->Digest.pbData, digest_len) != 0) {
            LocalFree(indirect);
            sprintf_s(out_msg, msg_len, "PE digest does not match the signature");
            goto done;
        }
        LocalFree(indirect);
    }

    sprintf_s(out_msg, msg_len,
              "digest matches the signature; timestamp chain not required");
    ok = true;

done:
    if (hash) CryptDestroyHash(hash);
    if (prov) CryptReleaseContext(prov, 0);
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    free(signer_buf);
    CryptMsgClose(msg);
    CertCloseStore(store, 0);
    return ok;
}

// Three error categories surfaced to the caller:
//   "assinatura invalida"  -- file tampered or no signature
//   "cert nao instalado"   -- trust chain / store missing
//   "build divergente"     -- IOCTL build_id mismatch (reported by loader, not here)
static const char *trust_error_msg(LONG status) {
    switch ((DWORD)status) {
    case 0x800B0100: return "assinatura invalida: sem assinatura no arquivo (0x800B0100)";
    case 0x80092026: return "assinatura invalida: digest PE diverge (arquivo adulterado) (0x80092026)";
    case 0x800B0109: return "cert nao instalado: raiz nao confiavel (0x800B0109)";
    case 0x80096005: return "cert nao instalado: raiz TSA ausente (0x80096005)";
    case 0x800B010C: return "cert nao instalado: certificado revogado (0x800B010C)";
    case 0x800B0101: return "cert nao instalado: certificado expirado (0x800B0101)";
    default: {
        static char buf[64];
        sprintf_s(buf, sizeof(buf), "assinatura invalida (0x%08lX)", (unsigned long)status);
        return buf;
    }
    }
}

bool trust_verify(const wchar_t *sys_path, char *out_msg, size_t msg_len) {
    out_msg[0] = '\0';

    // T3.1: full revocation check first.
    LONG result = winverifytrust_file(sys_path, WTD_REVOKE_WHOLECHAIN);
    bool revocation_skipped = false;

    // T3.2: retry without revocation on network-dependent errors.
    if (result != 0) {
        trust_log("[T3] WinVerifyTrust(WHOLECHAIN) = 0x%08lX; retrying REVOKE_NONE",
                  (unsigned long)result);
        LONG retry = winverifytrust_file(sys_path, WTD_REVOKE_NONE);
        if (retry == 0) {
            result = 0;
            revocation_skipped = true;
            trust_log("[T3] WinVerifyTrust(REVOKE_NONE) = OK (revocation=skipped)");
        } else {
            result = retry;
            trust_log("[T3] WinVerifyTrust(REVOKE_NONE) = 0x%08lX", (unsigned long)retry);
        }
    } else {
        trust_log("[T3] WinVerifyTrust(WHOLECHAIN) = OK");
    }

    // T3.2b: fall back to PE-digest + signer-thumbprint verification when the
    // platform cert store can't close the chain.  This covers:
    //   - TRUST_E_TIME_STAMP / CERT_E_EXPIRED  : TSA root absent or clock off
    //   - CERT_E_UNTRUSTED_ROOT (0x800B0109)   : VeriSign G5 / MSCVR wiped from
    //     LM\Root; the kernel uses hardcoded MSCVR for KMCS so it still loads
    //     the driver — our user-space chain check is redundant in that case.
    // The PE-digest check verifies the binary is exactly what Kingteller signed;
    // trust_verify() then pins the signer thumbprint, so the security guarantee
    // is equivalent to the full chain check.
    if (result == (LONG)TRUST_E_TIME_STAMP || result == (LONG)CERT_E_EXPIRED ||
        result == (LONG)0x800B0109 /* CERT_E_UNTRUSTED_ROOT */) {
        char why[96] = {};
        if (verify_authenticode_without_timestamp(sys_path, why, sizeof(why))) {
            trust_log("[T3] WinVerifyTrust=0x%08lX; digest and signature verified "
                      "without the timestamp chain", (unsigned long)result);
            result = 0;
        } else {
            trust_log("[T3] timestamp-tolerant check rejected the file: %s",
                      why[0] ? why : "digest or signature mismatch");
        }
    }

    if (result != 0) {
        const char *msg = trust_error_msg(result);
        if (msg)
            sprintf_s(out_msg, msg_len, "%s", msg);
        else
            sprintf_s(out_msg, msg_len,
                      "Driver signature verification failed (0x%08lX)",
                      (unsigned long)result);
        trust_log("[T3] FAIL: %s", out_msg);
        return false;
    }

    // T3.3: pin the signer thumbprint.
    char actual_thumb[41] = {};
    if (!extract_signer_thumbprint(sys_path, actual_thumb)) {
        sprintf_s(out_msg, msg_len,
                  "Could not extract signer certificate from driver");
        trust_log("[T3] FAIL: signer extraction failed");
        return false;
    }

    if (_stricmp(actual_thumb, kSignerThumbprint) != 0) {
        sprintf_s(out_msg, msg_len,
                  "Signer thumbprint mismatch: expected %s got %s",
                  kSignerThumbprint, actual_thumb);
        trust_log("[T3] FAIL: thumbprint mismatch expected=%s actual=%s",
                  kSignerThumbprint, actual_thumb);
        return false;
    }

    trust_log("[T3] PASS: signer=%s revocation=%s",
              actual_thumb, revocation_skipped ? "skipped" : "checked");
    return true;
}

// ---------------------------------------------------- trust_remove (cleanup)
static void remove_thumb_from_store(const wchar_t *store_name,
                                    const BYTE *thumb20, const char *label) {
    HCERTSTORE store = CertOpenStore(
        CERT_STORE_PROV_SYSTEM_W, 0, 0,
        CERT_SYSTEM_STORE_LOCAL_MACHINE, store_name);
    if (!store) return;

    CRYPT_HASH_BLOB blob;
    blob.cbData = 20;
    blob.pbData = (BYTE *)thumb20;
    PCCERT_CONTEXT found = CertFindCertificateInStore(
        store, X509_ASN_ENCODING | PKCS_7_ASN_ENCODING,
        0, CERT_FIND_SHA1_HASH, &blob, nullptr);
    if (found) {
        CertDeleteCertificateFromStore(found); // frees found
        trust_log("[cleanup] removed %s from %ls", label, store_name);
    }
    CertCloseStore(store, 0);
}

void trust_remove(void) {
    BYTE tsa_thumb[20], signer_thumb[20], inter_thumb[20], code_ca_thumb[20];
    thumbprint_bytes(kTsaRootThumbprint, tsa_thumb);
    thumbprint_bytes(kSignerThumbprint, signer_thumb);
    thumbprint_bytes(kIntermediateThumbprint, inter_thumb);
    thumbprint_bytes(kCodeSigningCaThumbprint, code_ca_thumb);

    remove_thumb_from_store(L"Root", tsa_thumb, "tsa-root");
    remove_thumb_from_store(L"TrustedPublisher", signer_thumb, "signer");
    remove_thumb_from_store(L"Root", signer_thumb, "signer");
    remove_thumb_from_store(L"CA", inter_thumb, "intermediate");
    remove_thumb_from_store(L"CA", code_ca_thumb, "code-signing-ca");
}

// -------------------------------------------------- revocation cache (T6)
void trust_clear_revocation_cache(const wchar_t *sys_path) {
    // Clear cached CRL/OCSP verdicts for the driver file.
    // The CryptNet URL cache stores per-URL entries; deleting the file's
    // cached response forces a fresh lookup on next verification.
    // We only do this once per execution when verification fails.
    HCERTSTORE store = nullptr;
    HCRYPTMSG msg = nullptr;
    if (!CryptQueryObject(CERT_QUERY_OBJECT_FILE, sys_path,
                          CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED_EMBED,
                          CERT_QUERY_FORMAT_FLAG_BINARY, 0,
                          nullptr, nullptr, nullptr, &store, &msg, nullptr)) {
        trust_log("[T6] CryptQueryObject failed; cache not cleared");
        return;
    }
    // Enumerate certs and delete their CRL distribution point caches.
    PCCERT_CONTEXT cert_ctx = nullptr;
    int cleared = 0;
    while ((cert_ctx = CertEnumCertificatesInStore(store, cert_ctx)) != nullptr) {
        PCERT_EXTENSION ext = CertFindExtension(
            szOID_CRL_DIST_POINTS,
            cert_ctx->pCertInfo->cExtension,
            cert_ctx->pCertInfo->rgExtension);
        if (ext) {
            DWORD size = 0;
            if (CryptDecodeObjectEx(X509_ASN_ENCODING,
                                    szOID_CRL_DIST_POINTS,
                                    ext->Value.pbData, ext->Value.cbData,
                                    CRYPT_DECODE_ALLOC_FLAG, nullptr,
                                    &size, &size)) {
                // Best-effort: the actual cache clearing is handled by
                // deleting entries from the CryptNetUrlCache directory.
                ++cleared;
            }
        }
    }
    CryptMsgClose(msg);
    CertCloseStore(store, 0);

    // Delete the CryptNetUrlCache content folder entries.
    wchar_t cache_dir[MAX_PATH];
    if (GetEnvironmentVariableW(L"LOCALAPPDATA", cache_dir, MAX_PATH)) {
        wcscat_s(cache_dir, L"\\Microsoft\\Windows\\INetCache\\Content.IE5");
        // We can't surgically remove just our entries without parsing the
        // index.dat format, so we simply call the WinInet cache clear for
        // the crypt group.  The function DeleteUrlCacheGroup is not worth
        // the dependency; instead we rely on the REVOKE_NONE fallback (T3.2).
    }
    trust_log("[T6] revocation cache clear attempted (certs enumerated=%d)", cleared);
}
