#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <mmsystem.h>
#include <stdint.h>
#include <math.h>
#include <vector>

#include "menu_sound.h"

#pragma comment(lib, "winmm.lib")

namespace {

constexpr int kSampleRate = 44100;
constexpr float kPi = 3.14159265358979f;

std::vector<BYTE> g_wav[BR_MENU_SOUND_COUNT];
bool g_built = false;
bool g_enabled = true;

void append_u16(std::vector<BYTE>& out, unsigned int value)
{
    out.push_back((BYTE)(value & 0xFF));
    out.push_back((BYTE)((value >> 8) & 0xFF));
}

void append_u32(std::vector<BYTE>& out, unsigned int value)
{
    out.push_back((BYTE)(value & 0xFF));
    out.push_back((BYTE)((value >> 8) & 0xFF));
    out.push_back((BYTE)((value >> 16) & 0xFF));
    out.push_back((BYTE)((value >> 24) & 0xFF));
}

void append_tag(std::vector<BYTE>& out, const char* tag)
{
    for (int i = 0; i < 4; ++i) out.push_back((BYTE)tag[i]);
}

/* Builds a mono 16-bit PCM WAV from a sample callback taking seconds. */
template <typename SampleFn>
std::vector<BYTE> build_wav(float duration_seconds, SampleFn sample)
{
    const int frames = (int)(duration_seconds * (float)kSampleRate);
    const unsigned int data_bytes = (unsigned int)frames * 2u;

    std::vector<BYTE> wav;
    wav.reserve(44u + data_bytes);
    append_tag(wav, "RIFF");
    append_u32(wav, 36u + data_bytes);
    append_tag(wav, "WAVE");
    append_tag(wav, "fmt ");
    append_u32(wav, 16u);
    append_u16(wav, 1u);                      // PCM
    append_u16(wav, 1u);                      // mono
    append_u32(wav, (unsigned int)kSampleRate);
    append_u32(wav, (unsigned int)kSampleRate * 2u);
    append_u16(wav, 2u);                      // block align
    append_u16(wav, 16u);                     // bits per sample
    append_tag(wav, "data");
    append_u32(wav, data_bytes);

    for (int i = 0; i < frames; ++i) {
        const float t = (float)i / (float)kSampleRate;
        float value = sample(t, (float)i / (float)frames);
        if (value < -1.0f) value = -1.0f;
        if (value > 1.0f) value = 1.0f;
        const int pcm = (int)lroundf(value * 32767.0f);
        append_u16(wav, (unsigned int)(pcm & 0xFFFF));
    }
    return wav;
}

void build_sounds()
{
    if (g_built) return;
    g_built = true;

    // Soft high tick for hover: quick pitch rise with a short decay.
    g_wav[BR_MENU_SOUND_HOVER] = build_wav(0.055f, [](float t, float p) {
        const float attack = p < 0.08f ? p / 0.08f : 1.0f;
        const float decay = expf(-t * 58.0f);
        const float fade = p > 0.85f ? (1.0f - p) / 0.15f : 1.0f;
        const float freq = 1320.0f + 420.0f * p;
        const float phase = 2.0f * kPi * freq * t;
        const float tone = sinf(phase) + 0.18f * sinf(phase * 2.0f);
        return tone * attack * decay * fade * 0.22f;
    });

    // Crisp activation pop: lower body with an upward chirp.
    g_wav[BR_MENU_SOUND_CLICK] = build_wav(0.105f, [](float t, float p) {
        const float attack = p < 0.04f ? p / 0.04f : 1.0f;
        const float decay = expf(-t * 30.0f);
        const float fade = p > 0.88f ? (1.0f - p) / 0.12f : 1.0f;
        const float freq = 560.0f + 520.0f * p;
        const float phase = 2.0f * kPi * freq * t;
        const float tone = sinf(phase) + 0.22f * sinf(phase * 2.0f);
        return tone * attack * decay * fade * 0.30f;
    });
}

}  // namespace

void br_menu_sound_play(int kind)
{
    if (!g_enabled || kind < 0 || kind >= BR_MENU_SOUND_COUNT) return;
    build_sounds();
    const std::vector<BYTE>& wav = g_wav[kind];
    if (wav.empty()) return;
    PlaySoundW(reinterpret_cast<LPCWSTR>(wav.data()), nullptr,
               SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
}

void br_menu_sound_set_enabled(bool enabled)
{
    g_enabled = enabled;
}

bool br_menu_sound_enabled()
{
    return g_enabled;
}
