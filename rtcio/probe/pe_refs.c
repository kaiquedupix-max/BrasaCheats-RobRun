/* pe_refs: locate code in a PE image that references the IAT slots of the
 * given imported functions (RIP-relative rel32 fields).
 * Usage: pe_refs.exe <image.dll> <function> [function...] */
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <stdio.h>
#include <string.h>

#define MAX_FUNCS 32

static BYTE *g_data;
static DWORD g_size;
static WORD g_section_count;
static DWORD g_opt_off;
static ULONGLONG g_image_base;

typedef struct { char name[9]; DWORD vsize, rva, raw_size, raw_ptr; } Section;

static Section g_sections[96];

static DWORD rva_to_off(DWORD rva)
{
    for (WORD i = 0; i < g_section_count; ++i) {
        const DWORD span = g_sections[i].vsize > g_sections[i].raw_size
            ? g_sections[i].vsize : g_sections[i].raw_size;
        if (rva >= g_sections[i].rva && rva < g_sections[i].rva + span)
            return g_sections[i].raw_ptr + (rva - g_sections[i].rva);
    }
    return 0xFFFFFFFFu;
}

static const char *string_at(DWORD rva)
{
    const DWORD off = rva_to_off(rva);
    if (off >= g_size) return "";
    return (const char *)(g_data + off);
}

static ULONG read_u32(DWORD off)
{
    ULONG v = 0;
    memcpy(&v, g_data + off, 4);
    return v;
}

static ULONGLONG read_u64(DWORD off)
{
    ULONGLONG v = 0;
    memcpy(&v, g_data + off, 8);
    return v;
}

static USHORT read_u16(DWORD off)
{
    USHORT v = 0;
    memcpy(&v, g_data + off, 2);
    return v;
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        printf("usage: pe_refs.exe <image> <function> [function...]\n");
        return 1;
    }
    HANDLE file = CreateFileA(argv[1], GENERIC_READ, FILE_SHARE_READ, NULL,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        printf("open failed win32=%lu\n", GetLastError());
        return 1;
    }
    g_size = GetFileSize(file, NULL);
    g_data = (BYTE *)malloc(g_size);
    DWORD got = 0;
    if (!g_data || !ReadFile(file, g_data, g_size, &got, NULL)) {
        printf("read failed win32=%lu\n", GetLastError());
        return 1;
    }
    CloseHandle(file);

    const DWORD pe = read_u32(0x3C);
    g_section_count = read_u16(pe + 6);
    const WORD opt_size = read_u16(pe + 20);
    g_opt_off = pe + 24;
    g_image_base = read_u64(g_opt_off + 24);
    const DWORD sec_off = g_opt_off + opt_size;
    for (WORD i = 0; i < g_section_count && i < 96; ++i) {
        memcpy(g_sections[i].name, g_data + sec_off + i * 40, 8);
        g_sections[i].name[8] = 0;
        g_sections[i].vsize = read_u32(sec_off + i * 40 + 8);
        g_sections[i].rva = read_u32(sec_off + i * 40 + 12);
        g_sections[i].raw_size = read_u32(sec_off + i * 40 + 16);
        g_sections[i].raw_ptr = read_u32(sec_off + i * 40 + 20);
    }
    printf("image_base=0x%llx sections=%u\n", g_image_base, g_section_count);

    /* call:<rva> — list every E8 rel32 call to that target in .text. */
    if (strncmp(argv[2], "call:", 5) == 0) {
        const DWORD target = (DWORD)strtoul(argv[2] + 5, NULL, 16);
        for (WORD s = 0; s < g_section_count; ++s) {
            if (g_sections[s].raw_size < 8) continue;
            const DWORD start = g_sections[s].raw_ptr;
            const DWORD end = start + g_sections[s].raw_size - 5;
            for (DWORD off = start; off < end; ++off) {
                if (g_data[off] != 0xE8) continue;
                const DWORD rva = g_sections[s].rva + (off - start);
                if (read_u32(off + 1) + rva + 5 == target)
                    printf("call %-8s rva=0x%08lx va=0x%llx\n",
                        g_sections[s].name, rva, g_image_base + rva);
            }
        }
        free(g_data);
        return 0;
    }

    const DWORD imp_rva = read_u32(g_opt_off + 120);
    const DWORD desc_off = rva_to_off(imp_rva);
    DWORD iat_rva[MAX_FUNCS];
    const char *iat_name[MAX_FUNCS];
    int iat_count = 0;
    for (DWORD d = 0;; ++d) {
        const DWORD base = desc_off + d * 20;
        if (base + 20 > g_size) break;
        const DWORD ilt = read_u32(base);
        const DWORD name_rva = read_u32(base + 12);
        const DWORD ft = read_u32(base + 16);
        if (ilt == 0 && name_rva == 0) break;
        if (getenv("PE_REFS_VERBOSE"))
            printf("desc %lu: ilt=0x%08lx ft=0x%08lx dll=%s\n", d, ilt, ft,
                string_at(name_rva));
        const DWORD ilt_off = rva_to_off(ilt ? ilt : ft);
        if (ilt_off == 0xFFFFFFFFu) continue;
        for (DWORD k = 0;; ++k) {
            const ULONGLONG v = read_u64(ilt_off + k * 8);
            if (v == 0) break;
            if (v & 0x8000000000000000ULL) continue;
            const char *fn = string_at((DWORD)v + 2);
            if (getenv("PE_REFS_VERBOSE") && k < 4)
                printf("    thunk %lu: rva=0x%llx off=0x%08lx name='%s'\n", k, v,
                    rva_to_off((DWORD)v), fn);
            for (int a = 2; a < argc && iat_count < MAX_FUNCS; ++a) {
                if (strcmp(fn, argv[a]) == 0) {
                    iat_rva[iat_count] = ft + k * 8;
                    iat_name[iat_count] = fn;
                    printf("import %-28s iat_rva=0x%08lx va=0x%llx\n", fn,
                        iat_rva[iat_count], g_image_base + iat_rva[iat_count]);
                    ++iat_count;
                }
            }
        }
    }

    for (int t = 0; t < iat_count; ++t) {
        const DWORD target = iat_rva[t];
        printf("refs to %s (0x%08lx):\n", iat_name[t], target);
        for (WORD s = 0; s < g_section_count; ++s) {
            if (g_sections[s].raw_size < 8) continue;
            const DWORD start = g_sections[s].raw_ptr;
            const DWORD end = start + g_sections[s].raw_size - 4;
            for (DWORD off = start; off < end; ++off) {
                const DWORD rva = g_sections[s].rva + (off - start);
                if (read_u32(off) + rva + 4 == target)
                    printf("  %-8s rva=0x%08lx va=0x%llx bytes=%02x %02x %02x\n",
                        g_sections[s].name, rva, g_image_base + rva,
                        g_data[off - 3], g_data[off - 2], g_data[off - 1]);
            }
        }
    }
    free(g_data);
    return 0;
}
