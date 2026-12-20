#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "rr_discord_fb.h"

struct DiscordFramebufferHeader {
    UINT Magic;
    volatile LONG FrameCount;
    UINT NoClue;
    UINT Width;
    UINT Height;
    BYTE Buffer[1];
};

static HANDLE g_mapping;
static DiscordFramebufferHeader* g_header;
static uint32_t g_pid;
static DWORD g_retry_at;
static DWORD g_last_error_pid;
static DWORD g_last_error;
static DWORD g_last_report;
static uint64_t g_frames;

static void discord_log(const char* format, ...)
{
    char path[MAX_PATH];
    const DWORD length = GetModuleFileNameA(NULL, path, sizeof(path));
    if (!length || length >= sizeof(path)) return;
    char* slash = strrchr(path, '\\');
    if (!slash) return;
    slash[1] = '\0';
    strncat_s(path, sizeof(path), "discord-overlay.log", _TRUNCATE);
    FILE* file = fopen(path, "a");
    if (!file) return;
    fprintf(file, "%lu ", (unsigned long)GetTickCount());
    va_list args;
    va_start(args, format);
    vfprintf(file, format, args);
    va_end(args);
    fputc('\n', file);
    fclose(file);
}

void rr_discord_fb_disconnect(void)
{
    if (g_header || g_mapping)
        discord_log("[DISCORD:FB] desconectado pid=%lu quadros=%llu",
            (unsigned long)g_pid, (unsigned long long)g_frames);
    if (g_header) UnmapViewOfFile(g_header);
    if (g_mapping) CloseHandle(g_mapping);
    g_header = NULL;
    g_mapping = NULL;
    g_pid = 0;
    g_frames = 0;
    g_last_report = 0;
}

int rr_discord_fb_connected(void)
{
    return g_header != NULL;
}

static int discord_fb_connect(uint32_t pid, DWORD now)
{
    char name[128];
    if (!pid || sprintf_s(name, sizeof(name),
            "DiscordOverlay_Framebuffer_Memory_%lu", (unsigned long)pid) < 0)
        return 0;

    HANDLE mapping = OpenFileMappingA(FILE_MAP_ALL_ACCESS, FALSE, name);
    if (!mapping) {
        const DWORD error = GetLastError();
        if (g_last_error_pid != pid || g_last_error != error) {
            discord_log("[DISCORD:FB] aguardando pid=%lu erro=%lu",
                (unsigned long)pid, (unsigned long)error);
            g_last_error_pid = pid;
            g_last_error = error;
        }
        g_retry_at = now + 3000;
        return 0;
    }

    DiscordFramebufferHeader* header =
        (DiscordFramebufferHeader*)MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, 0);
    if (!header) {
        const DWORD error = GetLastError();
        CloseHandle(mapping);
        if (g_last_error_pid != pid || g_last_error != error) {
            discord_log("[DISCORD:FB] falha ao mapear pid=%lu erro=%lu",
                (unsigned long)pid, (unsigned long)error);
            g_last_error_pid = pid;
            g_last_error = error;
        }
        g_retry_at = now + 3000;
        return 0;
    }

    MEMORY_BASIC_INFORMATION mbi;
    ZeroMemory(&mbi, sizeof(mbi));
    if (!VirtualQuery(header, &mbi, sizeof(mbi)) ||
        mbi.State != MEM_COMMIT ||
        mbi.RegionSize < offsetof(DiscordFramebufferHeader, Buffer)) {
        UnmapViewOfFile(header);
        CloseHandle(mapping);
        discord_log("[DISCORD:FB] cabecalho compartilhado invalido pid=%lu",
            (unsigned long)pid);
        g_retry_at = now + 3000;
        return 0;
    }

    g_mapping = mapping;
    g_header = header;
    g_pid = pid;
    g_last_error_pid = 0;
    g_last_error = 0;
    g_frames = 0;
    g_last_report = now;
    g_retry_at = now + 3000;
    discord_log("[DISCORD:FB] conectado pid=%lu magic=0x%08lX tamanho=%ux%u",
        (unsigned long)pid, (unsigned long)header->Magic,
        header->Width, header->Height);
    return 1;
}

static int shared_buffer_capacity(size_t required)
{
    MEMORY_BASIC_INFORMATION mbi;
    ZeroMemory(&mbi, sizeof(mbi));
    if (!g_header || !VirtualQuery(g_header, &mbi, sizeof(mbi)) ||
        mbi.State != MEM_COMMIT)
        return 0;
    const uintptr_t view = (uintptr_t)g_header;
    const uintptr_t base = (uintptr_t)mbi.BaseAddress;
    if (view < base || view - base > mbi.RegionSize) return 0;
    return required <= mbi.RegionSize - (size_t)(view - base);
}

static BYTE unpremultiply(BYTE channel, BYTE alpha)
{
    if (!alpha) return 0;
    unsigned value = ((unsigned)channel * 255u + (unsigned)alpha / 2u) /
        (unsigned)alpha;
    return (BYTE)(value > 255u ? 255u : value);
}

int rr_discord_fb_publish(uint32_t pid, const void* source,
                          uint32_t width, uint32_t height, size_t row_pitch)
{
    const DWORD now = GetTickCount();
    if (!pid) {
        if (g_header || g_mapping) rr_discord_fb_disconnect();
        return 0;
    }
    if (!source || !width || !height || width > 16384 || height > 16384 ||
        row_pitch < (size_t)width * 4u)
        return 0;

    if (g_header && g_pid != pid) {
        rr_discord_fb_disconnect();
        g_retry_at = 0;
    }
    if (!g_header) {
        if ((LONG)(now - g_retry_at) < 0) return 0;
        if (!discord_fb_connect(pid, now)) return 0;
    }

    const UINT target_width = g_header->Width;
    const UINT target_height = g_header->Height;
    if (!target_width || !target_height ||
        target_width > 16384 || target_height > 16384)
        return 0;

    const uint64_t bytes = (uint64_t)target_width * target_height * 4u;
    const uint64_t required = offsetof(DiscordFramebufferHeader, Buffer) + bytes;
    if (required > SIZE_MAX || !shared_buffer_capacity((size_t)required)) {
        discord_log("[DISCORD:FB] capacidade do buffer invalida pid=%lu tamanho=%ux%u",
            (unsigned long)g_pid, target_width, target_height);
        rr_discord_fb_disconnect();
        g_retry_at = now + 3000;
        return 0;
    }

    const BYTE* src = (const BYTE*)source;
    BYTE* dst = g_header->Buffer;
    for (UINT y = 0; y < target_height; ++y) {
        const UINT sy = (UINT)(((uint64_t)y * height) / target_height);
        const BYTE* src_row = src + (size_t)sy * row_pitch;
        BYTE* dst_row = dst + (size_t)y * target_width * 4u;
        for (UINT x = 0; x < target_width; ++x) {
            const UINT sx = (UINT)(((uint64_t)x * width) / target_width);
            const BYTE* pixel = src_row + (size_t)sx * 4u;
            BYTE* output = dst_row + (size_t)x * 4u;
            const BYTE alpha = pixel[3];
            output[0] = unpremultiply(pixel[0], alpha);
            output[1] = unpremultiply(pixel[1], alpha);
            output[2] = unpremultiply(pixel[2], alpha);
            output[3] = alpha;
        }
    }

    InterlockedIncrement(&g_header->FrameCount);
    ++g_frames;
    if (now - g_last_report >= 10000) {
        discord_log("[DISCORD:FB] publicado pid=%lu quadros=%llu tamanho=%ux%u",
            (unsigned long)g_pid, (unsigned long long)g_frames,
            target_width, target_height);
        g_last_report = now;
    }
    return 1;
}
