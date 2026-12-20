#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <float.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <algorithm>

#include "imgui.h"
#include "menu_ui.h"
#include "menu_sound.h"
#include "rr_aimbot.h"

namespace {

constexpr float kWidth = 640.0f;
constexpr float kHeight = 410.0f;
constexpr float kSidebar = 62.0f;
constexpr float kSplitX = 349.0f;
constexpr float kLeftX = 84.0f;
constexpr float kLeftRight = 336.0f;
constexpr float kRightX = 362.0f;
constexpr float kRightRight = 616.0f;
constexpr float kContentTop = 64.0f;
constexpr float kContentBottom = 398.0f;

namespace Theme {
constexpr unsigned int Window = 0x0A080A;
constexpr unsigned int Sidebar = 0x0C090B;
constexpr unsigned int Row = 0x110D0F;
constexpr unsigned int RowHover = 0x1A1114;
constexpr unsigned int Popup = 0x0D0A0C;
constexpr unsigned int PopupHover = 0x1F1216;
constexpr unsigned int Line = 0x24171B;
constexpr unsigned int LineSoft = 0x160F12;
constexpr unsigned int Track = 0x2A1B1F;
constexpr unsigned int Text = 0xEFE9EA;
constexpr unsigned int SubText = 0xB4A4A8;
constexpr unsigned int Muted = 0x7E6A6F;
constexpr unsigned int White = 0xF6F2F3;
constexpr unsigned int Green = 0x52D628;
constexpr unsigned int Red = 0xE21E2A;
constexpr unsigned int Amber = 0x8D5700;
constexpr unsigned int Blue = 0x91A5D4;
constexpr unsigned int Success = 0x55D98A;
constexpr unsigned int Danger = 0xE45A67;
constexpr unsigned int Panel = 0x0E0A0C;
}  // namespace Theme

const char* const kIconTarget = "\xEF\x89\xB2";
const char* const kIconEye = "\xEE\xA2\x90";
const char* const kIconGlobe = "\xEE\x9D\xB4";
const char* const kIconColor = "\xEE\x9E\x90";
const char* const kIconSettings = "\xEE\x9C\x93";
const char* const kIconChevron = "\xEE\x9C\x8D";
const char* const kIconRefresh = "\xEE\x9C\xAC";
const char* const kIconSave = "\xEE\x9D\x8E";
const char* const kIconCheck = "\xEE\x9C\xBE";
const char* const kIconInfo = "\xEE\xA5\x86";
const char* const kIconFolder = "\xEE\xA2\xB7";

enum {
    COMBO_AIM_KEY = 1,
    COMBO_AIM_DPI = 2,
    COMBO_ESP_FONT = 3
};

struct ColorPickerState {
    bool open = false;
    int slot = 0;
    unsigned char original[3] = {};
    unsigned char working[3] = {};
    float hue = 0.0f;
    float saturation = 0.0f;
    float value = 0.0f;
};

struct ComboPopupState {
    int id = 0;
    ImVec2 min = ImVec2(0.0f, 0.0f);
    ImVec2 max = ImVec2(0.0f, 0.0f);
    float item_height = 30.0f;
    int item_count = 0;
    int hovered_item = -1;
    int* value = nullptr;
    const char* const* items = nullptr;
    void (*on_change)(int) = nullptr;
};

struct FrameState {
    BR_Config* config = nullptr;
    const BR_MenuContext* context = nullptr;
    ImDrawList* draw = nullptr;
    ImVec2 origin = ImVec2(0.0f, 0.0f);
    ImU32 accent = 0;
    float scale = 1.0f;
};

struct Col {
    float x = 0.0f;
    float right = 0.0f;
    float y = 0.0f;
    float w() const { return right - x; }
};

FrameState g_frame;
ComboPopupState g_combo;
ColorPickerState g_color;
bool g_eac_open = false;
bool g_click_consumed = false;
bool g_combo_click_handled = false;
bool g_escape_consumed = false;
ImGuiID g_hover_item = 0;
bool g_hover_seen = false;
ULONGLONG g_last_hover_sound = 0;
int g_page = 0;
char g_account_name[128] = {};
char g_account_plan[64] = {};
int g_account_days = -1;
char g_status_text[192] = {};
bool g_status_ok = true;
unsigned long long g_status_until = 0;

ImU32 rgba(unsigned int rgb, float alpha = 1.0f) {
    if (alpha < 0.0f) alpha = 0.0f;
    if (alpha > 1.0f) alpha = 1.0f;
    return IM_COL32((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF,
                    (int)(alpha * 255.0f + 0.5f));
}

ImU32 with_alpha(ImU32 color, float alpha) {
    if (alpha < 0.0f) alpha = 0.0f;
    if (alpha > 1.0f) alpha = 1.0f;
    return (color & 0x00FFFFFFu) | ((ImU32)(alpha * 255.0f + 0.5f) << 24);
}

float clampf(float value, float minimum, float maximum) {
    return std::max(minimum, std::min(value, maximum));
}

int clampi(int value, int minimum, int maximum) {
    return std::max(minimum, std::min(value, maximum));
}

ImU32 accent_color(float alpha = 1.0f) {
    return with_alpha(g_frame.accent, alpha);
}

ImFont* ui_font() {
    const BR_MenuAssets& a = g_frame.context->assets;
    return a.ui ? a.ui : ImGui::GetFont();
}

ImFont* bold_font() {
    const BR_MenuAssets& a = g_frame.context->assets;
    return a.ui_bold ? a.ui_bold : ui_font();
}

ImFont* icon_font() {
    const BR_MenuAssets& a = g_frame.context->assets;
    return a.icons ? a.icons : ui_font();
}

ImFont* esp_font(const BR_Config* config) {
    const BR_MenuAssets& a = g_frame.context->assets;
    const int index = config->esp_font_family >= 0 &&
        config->esp_font_family < 5 ? config->esp_font_family : 0;
    if (a.esp_preview_fonts[index]) return a.esp_preview_fonts[index];
    return ui_font();
}

float text_px() { return 13.0f * g_frame.scale; }
float small_px() { return 11.5f * g_frame.scale; }
float tiny_px() { return 10.0f * g_frame.scale; }
float icon_px() { return 18.5f * g_frame.scale; }
float title_px() { return 15.5f * g_frame.scale; }

ImVec2 measure(ImFont* font, float size, const char* text) {
    if (!font || !text) return ImVec2(0.0f, 0.0f);
    return font->CalcTextSizeA(size, FLT_MAX, 0.0f, text);
}

ImVec2 measure_wrapped(ImFont* font, float size, const char* text, float wrap) {
    if (!font || !text) return ImVec2(0.0f, 0.0f);
    return font->CalcTextSizeA(size, FLT_MAX, wrap, text);
}

// align: 0 left, 1 center, 2 right.
void draw_text(ImFont* font, float size, float left, float top, float right,
               float bottom, ImU32 color, const char* text, int align = 0) {
    if (!font || !text || !text[0] || right <= left || bottom <= top) return;
    const ImVec2 ts = measure(font, size, text);
    float x = left;
    if (align == 1) x = left + (right - left - ts.x) * 0.5f;
    else if (align == 2) x = right - ts.x;
    const float y = top + (bottom - top - ts.y) * 0.5f;
    g_frame.draw->PushClipRect(ImVec2(left, top), ImVec2(right, bottom), true);
    g_frame.draw->AddText(font, size, ImVec2(x, y), color, text);
    g_frame.draw->PopClipRect();
}

void draw_icon(const char* glyph, float left, float top, float right, float bottom,
               ImU32 color, float size = 0.0f) {
    if (size <= 0.0f) size = icon_px();
    draw_text(icon_font(), size, left, top, right, bottom, color, glyph, 1);
}

float draw_wrapped(ImFont* font, float size, float left, float top, float right,
                   ImU32 color, const char* text) {
    if (!font || !text || !text[0] || right <= left) return 0.0f;
    const float wrap = right - left;
    const ImVec2 ts = measure_wrapped(font, size, text, wrap);
    g_frame.draw->PushClipRect(ImVec2(left, top), ImVec2(right, top + ts.y + 2.0f), true);
    g_frame.draw->AddText(font, size, ImVec2(left, top), color, text, nullptr, wrap);
    g_frame.draw->PopClipRect();
    return ts.y;
}

bool mouse_in(float left, float top, float right, float bottom) {
    const ImVec2 m = ImGui::GetIO().MousePos;
    return m.x >= left && m.x <= right && m.y >= top && m.y <= bottom;
}

bool modal_open() {
    return g_color.open || g_eac_open;
}

bool in_combo_popup() {
    if (!g_combo.id) return false;
    const ImVec2 m = ImGui::GetIO().MousePos;
    return m.x >= g_combo.min.x && m.x <= g_combo.max.x &&
           m.y >= g_combo.min.y && m.y <= g_combo.max.y;
}

bool interactions_allowed() {
    return !modal_open() && !in_combo_popup();
}

void close_combo() {
    g_combo.id = 0;
    g_combo.hovered_item = -1;
    g_combo.value = nullptr;
    g_combo.items = nullptr;
    g_combo.on_change = nullptr;
    g_combo.item_count = 0;
}

// Runs an InvisibleButton when enabled; otherwise performs a read-only hit test
// so controls behind a modal or an open combo cannot be activated. Hovering a
// new enabled control also plays the soft UI hover tick.
bool hit_item(const ImVec2& pos, const ImVec2& size, bool enabled,
              bool* hovered_out = nullptr, bool* active_out = nullptr,
              bool* activated_out = nullptr) {
    bool hovered_now = false;
    ImGuiID item_id = 0;
    if (enabled) {
        ImGui::SetCursorScreenPos(pos);
        const bool clicked = ImGui::InvisibleButton("##hit", size);
        item_id = ImGui::GetItemID();
        hovered_now = ImGui::IsItemHovered();
        if (hovered_out) *hovered_out = hovered_now;
        if (active_out) *active_out = ImGui::IsItemActive();
        if (activated_out) *activated_out = ImGui::IsItemActivated();
        if (hovered_now) {
            g_hover_seen = true;
            if (item_id != g_hover_item) {
                g_hover_item = item_id;
                const ULONGLONG now = GetTickCount64();
                if (now - g_last_hover_sound >= 35ULL) {
                    g_last_hover_sound = now;
                    br_menu_sound_play(BR_MENU_SOUND_HOVER);
                }
            }
        }
        return clicked;
    }
    if (hovered_out) *hovered_out = mouse_in(pos.x, pos.y, pos.x + size.x, pos.y + size.y);
    if (active_out) *active_out = false;
    if (activated_out) *activated_out = false;
    return false;
}

void play_click_sound() {
    br_menu_sound_play(BR_MENU_SOUND_CLICK);
}

void fill_round(float left, float top, float right, float bottom, float radius, ImU32 color) {
    g_frame.draw->AddRectFilled(ImVec2(left, top), ImVec2(right, bottom), color, radius);
}

void stroke_round(float left, float top, float right, float bottom, float radius,
                  ImU32 color, float thickness = 1.0f) {
    g_frame.draw->AddRect(ImVec2(left, top), ImVec2(right, bottom), color, radius,
                          thickness);
}

void draw_panel(float left, float top, float right, float bottom) {
    fill_round(left, top, right, bottom, 6.0f, rgba(Theme::Panel, 0.88f));
    stroke_round(left, top, right, bottom, 6.0f, rgba(Theme::Line), 1.0f);
}

void draw_divider(float left, float right, float y) {
    g_frame.draw->AddLine(ImVec2(left, y + 0.5f), ImVec2(right, y + 0.5f),
                          rgba(Theme::LineSoft), 1.0f);
}

void set_status(const char* text, bool ok) {
    strncpy_s(g_status_text, sizeof(g_status_text), text ? text : "", _TRUNCATE);
    g_status_ok = ok;
    g_status_until = GetTickCount64() + 4200ULL;
}

void hsv_to_rgb(float hue, float saturation, float value, unsigned char out[3]) {
    hue = hue - floorf(hue);
    saturation = clampf(saturation, 0.0f, 1.0f);
    value = clampf(value, 0.0f, 1.0f);
    const float scaled = hue * 6.0f;
    const int sector = ((int)floorf(scaled)) % 6;
    const float fraction = scaled - floorf(scaled);
    const float p = value * (1.0f - saturation);
    const float q = value * (1.0f - fraction * saturation);
    const float t = value * (1.0f - (1.0f - fraction) * saturation);
    float r = value, g = value, b = value;
    switch (sector) {
        case 0: r = value; g = t; b = p; break;
        case 1: r = q; g = value; b = p; break;
        case 2: r = p; g = value; b = t; break;
        case 3: r = p; g = q; b = value; break;
        case 4: r = t; g = p; b = value; break;
        default: r = value; g = p; b = q; break;
    }
    out[0] = (unsigned char)(clampf(r, 0.0f, 1.0f) * 255.0f + 0.5f);
    out[1] = (unsigned char)(clampf(g, 0.0f, 1.0f) * 255.0f + 0.5f);
    out[2] = (unsigned char)(clampf(b, 0.0f, 1.0f) * 255.0f + 0.5f);
}

ImU32 hsv_color(float hue, float saturation, float value, float alpha = 1.0f) {
    unsigned char rgb[3];
    hsv_to_rgb(hue, saturation, value, rgb);
    return IM_COL32(rgb[0], rgb[1], rgb[2], (int)(alpha * 255.0f + 0.5f));
}

void rgb_to_hsv(const unsigned char rgb[3], float& hue, float& saturation, float& value) {
    const float r = rgb[0] / 255.0f;
    const float g = rgb[1] / 255.0f;
    const float b = rgb[2] / 255.0f;
    const float maximum = std::max(r, std::max(g, b));
    const float minimum = std::min(r, std::min(g, b));
    const float delta = maximum - minimum;
    value = maximum;
    saturation = maximum <= 0.00001f ? 0.0f : delta / maximum;
    if (delta <= 0.00001f) {
        hue = 0.0f;
        return;
    }
    if (maximum == r) hue = fmodf((g - b) / delta, 6.0f) / 6.0f;
    else if (maximum == g) hue = (((b - r) / delta) + 2.0f) / 6.0f;
    else hue = (((r - g) / delta) + 4.0f) / 6.0f;
    if (hue < 0.0f) hue += 1.0f;
}

void open_color_picker(BR_Config* config, int slot) {
    if (!config || slot < 0 || slot >= BR_COLOR_COUNT) return;
    g_color.open = true;
    g_color.slot = slot;
    for (int i = 0; i < 3; ++i) {
        g_color.original[i] = config->color[slot].rgb[i];
        g_color.working[i] = config->color[slot].rgb[i];
    }
    rgb_to_hsv(g_color.working, g_color.hue, g_color.saturation, g_color.value);
    close_combo();
}

void update_picker_from_hsv() {
    hsv_to_rgb(g_color.hue, g_color.saturation, g_color.value, g_color.working);
}

void close_color_picker() {
    g_color.open = false;
}

float character_aspect() {
    const BR_MenuAssets& a = g_frame.context->assets;
    if (a.character && a.character_width && a.character_height)
        return (float)a.character_width / (float)a.character_height;
    return 0.588f;
}

void draw_character_or_placeholder(const ImVec2& min, const ImVec2& max, ImU32 tint) {
    const BR_MenuAssets& a = g_frame.context->assets;
    if (a.character) {
        g_frame.draw->AddImage(a.character, min, max, ImVec2(0.0f, 0.0f),
                               ImVec2(1.0f, 1.0f), tint);
        return;
    }
    const float w = max.x - min.x;
    const float h = max.y - min.y;
    const float cx = min.x + w * 0.5f;
    const ImU32 body = IM_COL32(116, 122, 134, (tint >> 24) & 0xFF);
    g_frame.draw->AddCircleFilled(ImVec2(cx, min.y + h * 0.11f), w * 0.16f, body, 24);
    g_frame.draw->AddRectFilled(ImVec2(cx - w * 0.20f, min.y + h * 0.22f),
                                ImVec2(cx + w * 0.20f, min.y + h * 0.55f), body, w * 0.08f);
    g_frame.draw->AddLine(ImVec2(cx - w * 0.18f, min.y + h * 0.28f),
                          ImVec2(cx - w * 0.42f, min.y + h * 0.52f), body, std::max(3.0f, w * 0.08f));
    g_frame.draw->AddLine(ImVec2(cx + w * 0.18f, min.y + h * 0.28f),
                          ImVec2(cx + w * 0.42f, min.y + h * 0.52f), body, std::max(3.0f, w * 0.08f));
    g_frame.draw->AddLine(ImVec2(cx - w * 0.10f, min.y + h * 0.55f),
                          ImVec2(cx - w * 0.16f, min.y + h * 0.95f), body, std::max(3.0f, w * 0.09f));
    g_frame.draw->AddLine(ImVec2(cx + w * 0.10f, min.y + h * 0.55f),
                          ImVec2(cx + w * 0.16f, min.y + h * 0.95f), body, std::max(3.0f, w * 0.09f));
}

void section_label(Col& c, const char* label) {
    draw_text(ui_font(), tiny_px(), c.x, c.y, c.right, c.y + 16.0f,
              accent_color(0.88f), label, 0);
    c.y += 20.0f;
}

void column_divider(Col& c) {
    draw_divider(c.x, c.right, c.y);
    c.y += 8.0f;
}

void column_note(Col& c, const char* text, ImU32 color, float gap = 8.0f) {
    const float height = draw_wrapped(ui_font(), tiny_px(), c.x, c.y, c.right, color, text);
    c.y += height + gap;
}

bool toggle_row(Col& c, const char* label, bool value, bool divider_below = false) {
    const float height = 36.0f;
    const float top = c.y;
    const float left = c.x;
    const float right = c.right;
    const bool enabled = interactions_allowed();
    bool hovered = false;
    bool clicked = false;
    ImGui::PushID(label);
    clicked = hit_item(ImVec2(left, top), ImVec2(right - left, height), enabled, &hovered);
    ImGui::PopID();
    if (clicked) {
        g_click_consumed = true;
        play_click_sound();
    }

    if (hovered && enabled)
        g_frame.draw->AddRectFilled(ImVec2(left, top), ImVec2(right, top + height),
                                    rgba(Theme::RowHover, 0.42f));
    draw_text(ui_font(), small_px(), left, top, right - 40.0f, top + height,
              hovered && enabled ? rgba(Theme::Text) : rgba(Theme::SubText), label, 0);

    const float center_x = right - 9.0f;
    const float center_y = top + height * 0.5f;
    const ImU32 ring = value ? accent_color(1.0f) : rgba(Theme::Muted);
    g_frame.draw->AddCircle(ImVec2(center_x, center_y), 5.2f, ring, 20, 1.1f);
    if (value) {
        g_frame.draw->AddCircleFilled(ImVec2(center_x, center_y), 2.3f,
                                      accent_color(1.0f), 16);
    }
    if (divider_below) draw_divider(left, right, top + height);
    c.y += height + (divider_below ? 1.0f : 0.0f);
    return clicked;
}

bool slider_row(Col& c, const char* label, int* value, int minimum, int maximum,
                const char* suffix, bool meters = false) {
    if (!value) return false;
    const float top = c.y;
    const float left = c.x;
    const float right = c.right;
    const float track_left = left;
    const float track_right = right - 16.0f;
    const float track_y = top + 31.0f;
    const bool enabled = interactions_allowed();

    int shown = *value;
    if (meters) shown = shown > 0 ? shown / 100 : 0;
    if (meters && shown == 0 && minimum > 0) shown = minimum;
    shown = clampi(shown, minimum, maximum);

    bool hovered = false, active = false, activated = false;
    ImGui::PushID(label);
    hit_item(ImVec2(left - 5.0f, top + 20.0f), ImVec2((right - left) + 10.0f, 24.0f),
             enabled, &hovered, &active, &activated);
    ImGui::PopID();
    if (activated) {
        g_click_consumed = true;
        play_click_sound();
    }

    bool changed = false;
    if (enabled && active) {
        const float ratio = clampf((ImGui::GetIO().MousePos.x - track_left) /
                                   (track_right - track_left), 0.0f, 1.0f);
        const int next = clampi((int)lroundf(minimum + ratio * (maximum - minimum)),
                                minimum, maximum);
        if (meters) {
            const int stored = next * 100;
            if (stored != *value) { *value = stored; changed = true; }
        } else {
            if (next != *value) { *value = next; changed = true; }
        }
        shown = next;
    }

    char value_text[32] = {};
    if (meters && shown == 0) strcpy_s(value_text, sizeof(value_text), "Sem limite");
    else snprintf(value_text, sizeof(value_text), "%d%s", shown, suffix ? suffix : "");

    draw_text(ui_font(), small_px(), left, top, right - 86.0f, top + 20.0f,
              rgba(Theme::SubText), label, 0);
    draw_text(ui_font(), small_px(), right - 82.0f, top, right, top + 20.0f,
              rgba(Theme::Text), value_text, 2);

    const float ratio = clampf((float)(shown - minimum) / (float)(maximum - minimum),
                               0.0f, 1.0f);
    const float thumb_x = track_left + (track_right - track_left) * ratio;
    fill_round(track_left, track_y - 2.0f, track_right, track_y + 2.0f, 2.0f,
               rgba(Theme::Track));
    fill_round(track_left, track_y - 2.0f, thumb_x, track_y + 2.0f, 2.0f,
               accent_color(1.0f));
    const ImU32 thumb = (hovered || active) ? rgba(Theme::White) : rgba(0xE2E5EA);
    fill_round(thumb_x - 5.3f, track_y - 5.3f, thumb_x + 5.3f, track_y + 5.3f,
               2.2f, thumb);

    c.y += 44.0f;
    return changed;
}

bool slider_meters_row(Col& c, const char* label, int* stored, int minimum_m,
                       int maximum_m) {
    return slider_row(c, label, stored, minimum_m, maximum_m, " m", true);
}

bool combo_row(Col& c, int id, const char* label, const char* const* items, int count,
               int* selected, void (*on_change)(int) = nullptr) {
    if (!items || count <= 0 || !selected) return false;
    *selected = clampi(*selected, 0, count - 1);
    const float top = c.y;
    const float left = c.x;
    const float right = c.right;
    const float box_top = top + 22.0f;
    const float box_bottom = box_top + 34.0f;
    const bool enabled = interactions_allowed();
    const bool opened = g_combo.id == id;

    draw_text(ui_font(), small_px(), left, top, right, top + 19.0f,
              rgba(Theme::SubText), label, 0);

    bool hovered = false;
    bool clicked = false;
    ImGui::PushID(label);
    clicked = hit_item(ImVec2(left, box_top), ImVec2(right - left, 34.0f),
                       enabled, &hovered);
    ImGui::PopID();

    if (clicked) {
        g_click_consumed = true;
        g_combo_click_handled = true;
        play_click_sound();
        if (opened) {
            close_combo();
        } else {
            g_combo.id = id;
            g_combo.hovered_item = -1;
            g_combo.item_height = 28.0f;
            g_combo.item_count = count;
            g_combo.items = items;
            g_combo.value = selected;
            g_combo.on_change = on_change;
            float popup_top = box_bottom + 3.0f;
            const float popup_height = count * g_combo.item_height;
            if (popup_top + popup_height > g_frame.origin.y + kHeight - 10.0f)
                popup_top = box_top - 3.0f - popup_height;
            g_combo.min = ImVec2(left, popup_top);
            g_combo.max = ImVec2(right, popup_top + popup_height);
        }
    } else if (g_combo.id == id) {
        // Keep the popup attached to the combo if the column scrolls.
        g_combo.items = items;
        g_combo.value = selected;
        g_combo.on_change = on_change;
        g_combo.item_count = count;
        float popup_top = box_bottom + 3.0f;
        const float popup_height = count * g_combo.item_height;
        if (popup_top + popup_height > g_frame.origin.y + kHeight - 10.0f)
            popup_top = box_top - 3.0f - popup_height;
        g_combo.min = ImVec2(left, popup_top);
        g_combo.max = ImVec2(right, popup_top + popup_height);
    }

    const bool now_open = g_combo.id == id;
    fill_round(left, box_top, right, box_bottom, 3.0f,
               hovered || now_open ? rgba(Theme::RowHover) : rgba(Theme::Row));
    draw_divider(left, right, box_bottom - 1.0f);
    draw_text(ui_font(), small_px(), left + 13.0f, box_top, right - 38.0f, box_bottom,
              rgba(Theme::Text), items[*selected], 0);
    draw_icon(kIconChevron, right - 31.0f, box_top, right - 7.0f, box_bottom,
              now_open ? accent_color(1.0f) : rgba(Theme::Muted), icon_px() * 0.85f);

    c.y = box_bottom + 8.0f;
    return clicked;
}

void draw_combo_popup() {
    if (!g_combo.id || !g_combo.value || !g_combo.items || g_combo.item_count <= 0)
        return;
    const float left = g_combo.min.x;
    const float top = g_combo.min.y;
    const float right = g_combo.max.x;
    const float bottom = g_combo.max.y;
    const float item_h = g_combo.item_height;

    fill_round(left, top, right, bottom, 3.0f, rgba(Theme::Popup));
    stroke_round(left, top, right, bottom, 3.0f, rgba(Theme::Line), 1.0f);

    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const bool clicked = ImGui::IsMouseClicked(0);
    for (int i = 0; i < g_combo.item_count; ++i) {
        const float item_top = top + item_h * i;
        const float item_bottom = item_top + item_h;
        const bool hovered = !modal_open() &&
            mouse.x >= left && mouse.x <= right &&
            mouse.y >= item_top && mouse.y <= item_bottom;
        const bool selected = i == *g_combo.value;
        if (hovered) {
            fill_round(left + 2.0f, item_top + 1.0f, right - 2.0f, item_bottom - 1.0f,
                       2.0f, rgba(Theme::PopupHover));
            if (g_combo.hovered_item != i) {
                g_combo.hovered_item = i;
                br_menu_sound_play(BR_MENU_SOUND_HOVER);
            }
        } else if (g_combo.hovered_item == i) {
            g_combo.hovered_item = -1;
        }
        if (selected) {
            fill_round(left + 5.0f, item_top + 8.0f, left + 7.0f, item_bottom - 8.0f,
                       1.0f, accent_color(1.0f));
        }
        draw_text(ui_font(), small_px(), left + 13.0f, item_top, right - 10.0f,
                  item_bottom,
                  selected ? accent_color(1.0f) :
                  hovered ? rgba(Theme::Text) : rgba(Theme::SubText),
                  g_combo.items[i], 0);
        if (hovered && clicked) {
            *g_combo.value = i;
            if (g_combo.on_change) g_combo.on_change(i);
            g_click_consumed = true;
            g_combo_click_handled = true;
            play_click_sound();
            close_combo();
            return;
        }
    }
}

void color_row(Col& c, const char* label, int slot, BR_Config* config) {
    const float height = 37.0f;
    const float top = c.y;
    const float left = c.x;
    const float right = c.right;
    const bool enabled = interactions_allowed();
    bool hovered = false;
    bool clicked = false;
    ImGui::PushID(slot);
    clicked = hit_item(ImVec2(left, top), ImVec2(right - left, height),
                       enabled, &hovered);
    ImGui::PopID();
    if (clicked) {
        g_click_consumed = true;
        play_click_sound();
        open_color_picker(config, slot);
    }

    if (hovered && enabled && !g_color.open)
        g_frame.draw->AddRectFilled(ImVec2(left, top), ImVec2(right, top + height),
                                    rgba(Theme::RowHover, 0.42f));
    draw_text(ui_font(), small_px(), left, top, right - 92.0f, top + height,
              hovered && enabled ? rgba(Theme::Text) : rgba(Theme::SubText), label, 0);

    const unsigned char* rgb = config->color[slot].rgb;
    char hex[12] = {};
    snprintf(hex, sizeof(hex), "#%02X%02X%02X", rgb[0], rgb[1], rgb[2]);
    draw_text(ui_font(), tiny_px(), right - 92.0f, top, right - 30.0f, top + height,
              rgba(Theme::SubText, 0.82f), hex, 2);

    const float swatch_left = right - 22.0f;
    const float swatch_top = top + 13.5f;
    fill_round(swatch_left, swatch_top, right - 3.0f, swatch_top + 10.0f, 2.0f,
               IM_COL32(rgb[0], rgb[1], rgb[2], 255));
    stroke_round(swatch_left, swatch_top, right - 3.0f, swatch_top + 10.0f, 2.0f,
                 with_alpha(rgba(Theme::White), 0.10f), 1.0f);
    c.y += height;
}

bool draw_action_button_at(float left, float top, float right, float bottom,
                           const char* label, const char* glyph, bool accent = false,
                           bool danger = false) {
    const bool enabled = interactions_allowed();
    bool hovered = false;
    bool clicked = false;
    ImGui::PushID(label);
    clicked = hit_item(ImVec2(left, top), ImVec2(right - left, bottom - top),
                       enabled, &hovered);
    ImGui::PopID();
    if (clicked) {
        g_click_consumed = true;
        play_click_sound();
    }

    ImU32 background = rgba(Theme::Row);
    ImU32 border = rgba(Theme::Line);
    ImU32 foreground = rgba(Theme::Text);
    if (accent) {
        background = accent_color(hovered ? 0.90f : 0.72f);
        border = accent_color(1.0f);
        foreground = rgba(Theme::White);
    } else if (danger) {
        background = hovered ? rgba(0x35151B) : rgba(0x241116);
        border = rgba(Theme::Danger, hovered ? 0.95f : 0.55f);
        foreground = hovered ? rgba(Theme::White) : rgba(Theme::Danger);
    } else if (hovered) {
        background = rgba(Theme::RowHover);
        border = with_alpha(rgba(Theme::White), 0.12f);
    }

    fill_round(left, top, right, bottom, 4.0f, background);
    stroke_round(left, top, right, bottom, 4.0f, border, 1.0f);
    if (glyph) {
        draw_icon(glyph, left + 8.0f, top, left + 32.0f, bottom,
                  accent ? rgba(Theme::White) :
                  danger ? rgba(Theme::Danger) :
                  hovered ? rgba(Theme::Text) : rgba(Theme::Muted),
                  icon_px() * 0.88f);
    }
    draw_text(ui_font(), small_px(), left + (glyph ? 35.0f : 8.0f), top, right - 8.0f,
              bottom, foreground, label, 1);
    return clicked;
}

bool action_button(Col& c, const char* label, const char* glyph, float height = 32.0f,
                   bool accent = false, bool danger = false) {
    const bool clicked = draw_action_button_at(c.x, c.y, c.right, c.y + height,
                                               label, glyph, accent, danger);
    c.y += height + 8.0f;
    return clicked;
}

void begin_scroll_column(const char* id, float x, float y, float width, float height,
                         ImVec2& out_base, Col& out_col) {
    ImGui::SetCursorScreenPos(ImVec2(g_frame.origin.x + x, g_frame.origin.y + y));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, 4.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarRounding, 2.0f);
    const ImVec4 ac = ImGui::ColorConvertU32ToFloat4(g_frame.accent);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, ImVec4(ac.x, ac.y, ac.z, 0.10f));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, ImVec4(ac.x, ac.y, ac.z, 0.72f));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabHovered, ImVec4(ac.x, ac.y, ac.z, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabActive, ImVec4(ac.x, ac.y, ac.z, 1.0f));
    ImGui::BeginChild(id, ImVec2(width + 8.0f, height), ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings);
    const ImVec2 window_pos = ImGui::GetWindowPos();
    const float scroll_y = ImGui::GetScrollY();
    out_base = ImVec2(window_pos.x, window_pos.y - scroll_y);
    out_col.x = window_pos.x;
    out_col.right = window_pos.x + width;
    out_col.y = window_pos.y - scroll_y + 4.0f;
    // Page drawing goes through the parent window's draw list so popups and
    // modals always stay above it. Clip the scrolled column to its viewport so
    // rows cannot bleed into the header or the card above.
    g_frame.draw->PushClipRect(ImVec2(window_pos.x, window_pos.y),
                               ImVec2(window_pos.x + width, window_pos.y + height),
                               true);
}

void end_scroll_column(float content_height) {
    ImGui::SetCursorPos(ImVec2(0.0f, content_height));
    ImGui::Dummy(ImVec2(1.0f, 1.0f));
    g_frame.draw->PopClipRect();
    ImGui::EndChild();
    ImGui::PopStyleColor(6);
    ImGui::PopStyleVar(3);
}

void draw_page_header(const char* title, const char* subtitle) {
    const float ox = g_frame.origin.x;
    const float oy = g_frame.origin.y;
    fill_round(ox + kLeftX - 12.0f, oy + 25.0f, ox + kLeftX - 8.5f, oy + 43.0f,
               1.5f, accent_color(0.95f));
    draw_text(bold_font(), title_px(), ox + kLeftX, oy + 20.0f, ox + kLeftRight,
              oy + 48.0f, rgba(Theme::Text), title, 0);
    const ImVec2 title_size = measure(bold_font(), title_px(), title);
    draw_text(ui_font(), small_px(), ox + kLeftX + title_size.x + 12.0f, oy + 21.0f,
              ox + kLeftRight, oy + 47.0f, rgba(Theme::SubText), subtitle, 0);
    draw_text(bold_font(), tiny_px(), ox + kRightX, oy + 20.0f, ox + kRightRight,
              oy + 48.0f, accent_color(0.92f), "BRASA CHEATS - EXTERNAL", 2);
    draw_divider(ox + kLeftX, ox + kLeftRight, oy + 61.0f);
    draw_divider(ox + kRightX, ox + kRightRight, oy + 61.0f);
}

void draw_vertical_split() {
    const float ox = g_frame.origin.x;
    const float oy = g_frame.origin.y;
    g_frame.draw->AddLine(ImVec2(ox + kSplitX + 0.5f, oy + 13.0f),
                          ImVec2(ox + kSplitX + 0.5f, oy + 447.0f),
                          rgba(Theme::LineSoft), 1.0f);
}

void draw_connected_particles() {
    constexpr int particle_count = 26;
    constexpr float connection_distance = 92.0f;
    const float width = kWidth;
    const float height = kHeight;
    const float time = (float)(GetTickCount64() % 1000000ULL) / 1000.0f;
    const float left = kSidebar + 9.0f;
    const float usable_width = std::max(1.0f, width - left - 10.0f);
    const float usable_height = std::max(1.0f, height - 20.0f);
    ImVec2 points[particle_count];
    for (int index = 0; index < particle_count; ++index) {
        const float seed = (float)index;
        const float base_x = fmodf(seed * 87.13f + 19.0f, usable_width);
        const float base_y = fmodf(seed * 53.71f + 31.0f, usable_height);
        const float drift_x = time * (2.2f + fmodf(seed * 1.91f, 4.8f));
        const float drift_y = time * (1.2f + fmodf(seed * 1.37f, 3.2f));
        points[index].x = g_frame.origin.x + left + fmodf(
            base_x + drift_x + sinf(time * 0.43f + seed) * 10.0f + usable_width,
            usable_width);
        points[index].y = g_frame.origin.y + 10.0f + fmodf(
            base_y + drift_y + cosf(time * 0.37f + seed * 0.7f) * 8.0f + usable_height,
            usable_height);
    }
    for (int first = 0; first < particle_count; ++first) {
        for (int second = first + 1; second < particle_count; ++second) {
            const float dx = points[first].x - points[second].x;
            const float dy = points[first].y - points[second].y;
            const float distance = sqrtf(dx * dx + dy * dy);
            if (distance < connection_distance) {
                const float alpha = 0.13f * (1.0f - distance / connection_distance);
                g_frame.draw->AddLine(points[first], points[second],
                                      with_alpha(rgba(Theme::White), alpha), 0.8f);
            }
        }
    }
    for (int index = 0; index < particle_count; ++index) {
        g_frame.draw->AddCircleFilled(points[index], 1.25f,
                                      with_alpha(rgba(Theme::White), 0.48f), 8);
    }
}

void draw_sidebar() {
    const float ox = g_frame.origin.x;
    const float oy = g_frame.origin.y;
    g_frame.draw->AddRectFilled(ImVec2(ox, oy), ImVec2(ox + kSidebar, oy + kHeight),
                                rgba(Theme::Sidebar), 10.0f,
                                ImDrawFlags_RoundTopLeft | ImDrawFlags_RoundBottomLeft);
    g_frame.draw->AddLine(ImVec2(ox + kSidebar - 0.5f, oy),
                          ImVec2(ox + kSidebar - 0.5f, oy + kHeight),
                          rgba(Theme::LineSoft), 1.0f);

    static const char* const labels[5] = {
        "Aimbot", "Visual", "Mundo", "Cores", "Configurações"
    };
    static const char* const glyphs[5] = {
        kIconTarget, kIconEye, kIconGlobe, kIconColor, kIconSettings
    };

    // Brasa logo badge at the top of the sidebar. The logo artwork is
    // transparent, so it sits directly on the dark badge and is scaled so the
    // whole flame + wordmark stays inside the red ring (no white plate).
    const BR_MenuAssets& a = g_frame.context->assets;
    const float logo_cx = ox + 31.0f;
    const float logo_cy = oy + 35.0f;
    const float logo_radius = 22.0f;
    g_frame.draw->AddCircleFilled(ImVec2(logo_cx, logo_cy), logo_radius + 3.0f,
                                  accent_color(0.12f), 48);
    g_frame.draw->AddCircleFilled(ImVec2(logo_cx, logo_cy), logo_radius,
                                  rgba(Theme::Row), 48);
    g_frame.draw->AddCircleFilled(ImVec2(logo_cx, logo_cy), logo_radius - 1.5f,
                                  rgba(0x1A0E12), 48);
    if (a.logo && a.logo_width && a.logo_height) {
        // The farthest opaque pixel of the artwork sits at ~0.625 * min(w, h)
        // from the image centre; scaling by that radius keeps every pixel of
        // the logo inside the ring with a small breathing margin.
        const float inner_radius = logo_radius - 2.0f;
        const float art_radius =
            0.625f * (float)std::min(a.logo_width, a.logo_height);
        const float scale = inner_radius / art_radius;
        const float w = (float)a.logo_width * scale;
        const float h = (float)a.logo_height * scale;
        const ImVec2 min(logo_cx - w * 0.5f, logo_cy - h * 0.5f);
        g_frame.draw->AddImage(a.logo, min, ImVec2(min.x + w, min.y + h),
                               ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f),
                               IM_COL32(255, 255, 255, 255));
    } else {
        draw_text(bold_font(), 19.0f, logo_cx - 22.0f, logo_cy - 22.0f,
                  logo_cx + 22.0f, logo_cy + 22.0f, rgba(Theme::White), "B", 1);
    }
    g_frame.draw->AddCircle(ImVec2(logo_cx, logo_cy), logo_radius,
                            accent_color(0.92f), 48, 1.6f);

    const float ys[5] = { 66.0f, 120.0f, 174.0f, 228.0f, 282.0f };
    for (int i = 0; i < 5; ++i) {
        const float left = ox + 9.0f;
        const float right = ox + 53.0f;
        const float top = oy + ys[i];
        const float bottom = top + 43.0f;
        const bool enabled = interactions_allowed();
        bool hovered = false;
        bool clicked = false;
        ImGui::PushID(labels[i]);
        clicked = hit_item(ImVec2(left, top), ImVec2(right - left, 43.0f),
                           enabled, &hovered);
        ImGui::PopID();
        const bool selected = i == g_page;
        if (hovered && enabled)
            fill_round(left, top, right, bottom, 5.0f, rgba(Theme::RowHover));
        if (selected && enabled)
            fill_round(left, top, right, bottom, 5.0f, accent_color(0.10f));
        if (selected) {
            fill_round(ox + 7.5f, top + 14.0f, ox + 9.5f, top + 29.0f, 1.0f,
                       accent_color(0.95f));
        }
        draw_icon(glyphs[i], left, top, right, bottom,
                  selected ? rgba(Theme::Text) :
                  hovered ? rgba(Theme::Text, 0.92f) : rgba(Theme::SubText, 0.80f),
                  20.5f);
        if (clicked) {
            g_click_consumed = true;
            play_click_sound();
            g_page = i;
            close_combo();
        }
    }

    // Discord avatar tile at the bottom of the sidebar (kept inside the 410px
    // window with its caption). Falls back to the account initial (or the
    // Brasa logo) when no avatar was downloaded yet.
    const float tile_radius = 22.0f;
    const float avatar_radius = 20.4f;
    const float tile_cx = ox + 31.0f;
    const float tile_cy = oy + 358.0f;
    const ImVec2 av_min(tile_cx - avatar_radius, tile_cy - avatar_radius);
    const ImVec2 av_max(tile_cx + avatar_radius, tile_cy + avatar_radius);
    g_frame.draw->AddCircleFilled(ImVec2(tile_cx, tile_cy), tile_radius + 3.5f,
                                  accent_color(0.14f), 48);
    g_frame.draw->AddCircleFilled(ImVec2(tile_cx, tile_cy), tile_radius,
                                  rgba(Theme::Row), 48);
    if (a.account_avatar && a.account_avatar_width && a.account_avatar_height) {
        g_frame.draw->AddImageRounded(a.account_avatar, av_min, av_max,
            ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f),
            IM_COL32(255, 255, 255, 255), avatar_radius);
    } else if (a.logo && a.logo_width && a.logo_height) {
        const float max_w = 31.0f;
        const float max_h = 31.0f;
        const float aspect = (float)a.logo_width / (float)a.logo_height;
        float w = max_w, h = w / aspect;
        if (h > max_h) { h = max_h; w = h * aspect; }
        const ImVec2 min(tile_cx - w * 0.5f, tile_cy - h * 0.5f);
        g_frame.draw->AddImageRounded(a.logo, min, ImVec2(min.x + w, min.y + h),
                                      ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f),
                                      IM_COL32(255, 255, 255, 255), 8.0f);
    } else {
        char initial[2] = { 'B', 0 };
        if (g_account_name[0] >= 'a' && g_account_name[0] <= 'z')
            initial[0] = (char)(g_account_name[0] - ('a' - 'A'));
        else if (g_account_name[0] >= 'A' && g_account_name[0] <= 'Z')
            initial[0] = g_account_name[0];
        draw_text(bold_font(), 17.0f, av_min.x, av_min.y, av_max.x, av_max.y,
                  rgba(Theme::White), initial, 1);
    }
    g_frame.draw->AddCircle(ImVec2(tile_cx, tile_cy), tile_radius,
                            accent_color(0.85f), 48, 1.5f);

    char caption[24] = {};
    if (g_account_name[0]) {
        strncpy_s(caption, sizeof(caption), g_account_name, _TRUNCATE);
        if (strlen(g_account_name) > 9) {
            caption[8] = '.';
            caption[9] = '.';
            caption[10] = 0;
        }
    } else {
        strcpy_s(caption, sizeof(caption), "BRASA");
    }
    draw_text(ui_font(), 7.4f, ox + 4.0f, oy + 383.0f, ox + 58.0f, oy + 395.0f,
              accent_color(0.90f), caption, 1);
}

ImVec2 aim_picker_point(int joint, const ImVec2& image_min, float image_width,
                        float image_height) {
    const RR_AIMBOT_JOINT_UI* info = rr_aimbot_joint_ui(joint);
    const float x = info ? info->x : 0.5f;
    const float y = info ? info->y : 0.5f;
    return ImVec2(image_min.x + x * image_width, image_min.y + y * image_height);
}

float aim_picker_radius(int joint, float image_size) {
    const RR_AIMBOT_JOINT_UI* info = rr_aimbot_joint_ui(joint);
    const float base = info ? info->hit_radius * image_size * 0.55f : 7.0f;
    return clampf(base, 6.0f, 10.0f);
}

struct AimHitRegion {
    const char* name;
    uint32_t mask;
    int joints[4];
    float radius;
};

// Nine selectable hit regions shown in the picker. Each region maps to the
// underlying joint bits used by the aimbot, so the aimbot still resolves the
// exact bones it always did.
const AimHitRegion kAimRegions[] = {
    { "Cabeça", 1u << 4, { 4, -1 }, 8.5f },
    { "Pescoço", 1u << 3, { 3, -1 }, 8.0f },
    { "Peito", (1u << 2) | (1u << 5), { 2, -1 }, 9.0f },
    { "Braço esquerdo", (1u << 1) | (1u << 6) | (1u << 7), { 1, 6, 7, -1 }, 10.0f },
    { "Braço direito", (1u << 10) | (1u << 8) | (1u << 9), { 10, 8, 9, -1 }, 10.0f },
    { "Perna esquerda", (1u << 11) | (1u << 12) | (1u << 13), { 11, 12, 13, -1 }, 10.0f },
    { "Perna direita", (1u << 15) | (1u << 16) | (1u << 17), { 15, 16, 17, -1 }, 10.0f },
    { "Pé esquerdo", 1u << 14, { 14, -1 }, 8.0f },
    { "Pé direito", 1u << 18, { 18, -1 }, 8.0f }
};
constexpr int kAimRegionCount = (int)(sizeof(kAimRegions) / sizeof(kAimRegions[0]));
constexpr uint32_t kAimRegionAllMask = 0x7FFFEu;  // all joints except the hip center

ImVec2 aim_region_center(const AimHitRegion& region, const ImVec2& image_min,
                         float image_width, float image_height) {
    ImVec2 sum(0.0f, 0.0f);
    int count = 0;
    for (int i = 0; i < 4 && region.joints[i] >= 0; ++i) {
        const ImVec2 p = aim_picker_point(region.joints[i], image_min,
                                          image_width, image_height);
        sum.x += p.x;
        sum.y += p.y;
        ++count;
    }
    if (!count)
        return ImVec2(image_min.x + image_width * 0.5f,
                      image_min.y + image_height * 0.5f);
    return ImVec2(sum.x / (float)count, sum.y / (float)count);
}

void draw_aim_mannequin_card(Col& r, BR_Config* config) {
    const float top = r.y;
    const float bottom = top + 356.0f;
    draw_panel(r.x, top, r.right, bottom);
    draw_text(ui_font(), tiny_px(), r.x + 14.0f, top + 8.0f, r.right - 14.0f,
              top + 24.0f, rgba(Theme::Muted), "HITBOXES", 0);

    float aspect = character_aspect();
    float image_height = 226.0f;
    float image_width = image_height * aspect;
    if (image_width > 148.0f) {
        image_width = 148.0f;
        image_height = image_width / aspect;
    }
    const ImVec2 image_min(r.x + 16.0f, top + 30.0f);
    const ImVec2 image_max(image_min.x + image_width, image_min.y + image_height);
    draw_character_or_placeholder(image_min, image_max, IM_COL32(255, 255, 255, 235));

    uint32_t mask = (uint32_t)config->aa_joints & RR_AIMBOT_JOINT_ALL_MASK;
    const bool enabled = interactions_allowed();
    bool hovered = false;
    bool clicked = false;
    ImGui::PushID("##AimHitboxPicker");
    clicked = hit_item(image_min, ImVec2(image_width, image_height), enabled, &hovered);
    ImGui::PopID();

    const ImVec2 mouse = ImGui::GetIO().MousePos;
    int hovered_region = -1;
    float closest_ratio = 1.0f;
    if (hovered) {
        for (int index = 0; index < kAimRegionCount; ++index) {
            const AimHitRegion& region = kAimRegions[index];
            const ImVec2 point = aim_region_center(region, image_min, image_width, image_height);
            const float dx = mouse.x - point.x;
            const float dy = mouse.y - point.y;
            const float ratio = sqrtf(dx * dx + dy * dy) / (region.radius + 4.0f);
            if (ratio < closest_ratio) {
                closest_ratio = ratio;
                hovered_region = index;
            }
        }
    }
    if (clicked) {
        g_click_consumed = true;
        if (hovered_region >= 0) {
            play_click_sound();
            const uint32_t region_mask = kAimRegions[hovered_region].mask;
            const bool all_selected = (mask & region_mask) == region_mask;
            uint32_t next = all_selected ? (mask & ~region_mask) : (mask | region_mask);
            next &= RR_AIMBOT_JOINT_ALL_MASK;
            if (next) {
                config->aa_joints = (int)next;
                mask = next;
            }
        }
    }

    g_frame.draw->PushClipRect(image_min, image_max, true);
    for (int index = 0; index < kAimRegionCount; ++index) {
        const AimHitRegion& region = kAimRegions[index];
        const ImVec2 point = aim_region_center(region, image_min, image_width, image_height);
        const bool selected = (mask & region.mask) == region.mask;
        const bool partial = !selected && (mask & region.mask) != 0;
        const bool region_hovered = hovered_region == index;
        const float radius = region.radius;
        if (selected) {
            g_frame.draw->AddCircleFilled(point, radius + 3.5f,
                                          accent_color(0.26f), 24);
            g_frame.draw->AddCircleFilled(point, radius, accent_color(1.0f), 24);
        } else if (partial) {
            g_frame.draw->AddCircleFilled(point, radius, accent_color(0.22f), 24);
            g_frame.draw->AddCircle(point, radius - 0.5f, accent_color(0.85f), 24, 1.6f);
        } else {
            g_frame.draw->AddCircleFilled(point, radius - 1.0f,
                                          IM_COL32(75, 75, 85, 225), 24);
        }
        g_frame.draw->AddCircle(point, radius + (region_hovered ? 2.0f : 0.5f),
                                region_hovered ? rgba(Theme::White) :
                                selected ? with_alpha(rgba(Theme::White), 0.55f) :
                                partial ? accent_color(0.90f) :
                                IM_COL32(170, 170, 180, 200),
                                24, region_hovered ? 2.0f : 1.2f);
    }
    g_frame.draw->PopClipRect();

    const float list_x = image_max.x + 14.0f;
    const float list_right = r.right - 12.0f;
    const float list_top = top + 30.0f;
    const float list_bottom = image_max.y;
    draw_text(ui_font(), tiny_px(), list_x, list_top, list_right, list_top + 14.0f,
              rgba(Theme::Muted), "SELECIONADAS", 0);
    float line_y = list_top + 15.0f;
    const float line_h = std::max(10.5f, tiny_px() * 1.22f);
    int shown = 0;
    for (int index = 0; index < kAimRegionCount; ++index) {
        const AimHitRegion& region = kAimRegions[index];
        if (!(mask & region.mask)) continue;
        if (line_y + line_h > list_bottom + 1.0f) break;
        const bool full = (mask & region.mask) == region.mask;
        draw_text(ui_font(), tiny_px(), list_x, line_y, list_right, line_y + line_h,
                  full ? accent_color(0.95f) : accent_color(0.62f), region.name, 0);
        line_y += line_h;
        ++shown;
    }
    if (!shown) {
        draw_text(ui_font(), tiny_px(), list_x, list_top + 16.0f, list_right,
                  list_top + 32.0f, rgba(Theme::SubText), "Nenhuma hitbox", 0);
    }

    const float button_top = top + 270.0f;
    const float button_h = 32.0f;
    const float gap = 8.0f;
    const float button_w = (r.w() - 28.0f - gap) * 0.5f;
    if (draw_action_button_at(r.x + 14.0f, button_top,
                              r.x + 14.0f + button_w, button_top + button_h,
                              "Marcar todas", nullptr)) {
        config->aa_joints = (int)kAimRegionAllMask;
    }
    if (draw_action_button_at(r.x + 14.0f + button_w + gap, button_top,
                              r.right - 14.0f, button_top + button_h,
                              "Somente cabeça", nullptr)) {
        config->aa_joints = (int)rr_aimbot_region_mask(0);
    }
    draw_wrapped(ui_font(), tiny_px(), r.x + 14.0f, top + 314.0f, r.right - 14.0f,
                 rgba(Theme::SubText),
                 "O aimbot só atua com o menu fechado e a tecla escolhida pressionada.");
}

void page_aimbot(BR_Config* config) {
    draw_page_header("Aimbot", "Assistência de mira e filtros");

    ImVec2 base;
    Col c;
    begin_scroll_column("##aim_left", kLeftX, kContentTop, kLeftRight - kLeftX,
                        kContentBottom - kContentTop, base, c);

    const bool aim_on = config->aa_on != 0;
    if (toggle_row(c, "Ativar aimbot", aim_on)) {
        if (aim_on) config->aa_on = 0;
        else { close_combo(); g_eac_open = true; }
    }
    column_note(c,
        "O aimbot é detectado pelo Easy Anti-Cheat se usado de forma descarada. "
        "Não nos responsabilizamos por banimentos causados por aimbot.",
        rgba(Theme::Danger, 0.95f), 6.0f);
    column_note(c, "Feche o menu com Insert; depois segure a tecla escolhida.",
                rgba(Theme::SubText), 8.0f);

    static const char* const key_names[4] = {
        "Botão direito (RMB)", "Mouse 5", "Mouse 4", "Botão esquerdo (LMB)"
    };
    static const int key_values[4] = {
        VK_RBUTTON, VK_XBUTTON2, VK_XBUTTON1, VK_LBUTTON
    };
    static int key_sel = 0;
    if (g_combo.id != COMBO_AIM_KEY) {
        key_sel = 0;
        for (int i = 0; i < 4; ++i)
            if (config->aa_key == key_values[i]) { key_sel = i; break; }
    }
    auto key_changed = [](int selected) {
        if (g_frame.config && selected >= 0 && selected < 4)
            g_frame.config->aa_key = key_values[selected];
    };
    combo_row(c, COMBO_AIM_KEY, "Tecla de ativação", key_names, 4, &key_sel, key_changed);

    slider_row(c, "Suavidade (ms)", &config->aa_smooth, 0, 250, " ms");
    slider_row(c, "Raio do FOV (px)", &config->aa_fov_px, 10, 600, " px");
    if (toggle_row(c, "Mostrar círculo do FOV", config->aa_show_fov != 0))
        config->aa_show_fov = config->aa_show_fov ? 0 : 1;
    slider_meters_row(c, "Distância máxima", &config->aa_dist, 25, 1000);
    if (toggle_row(c, "Predição de movimento", config->aa_lead != 0))
        config->aa_lead = config->aa_lead ? 0 : 1;
    if (config->aa_lead)
        slider_row(c, "Antecipação (ms)", &config->aa_lead_ms, 0, 200, " ms");
    slider_row(c, "Chance de acerto (%)", &config->aa_hit_chance, 0, 100, "%");
    if (toggle_row(c, "Hitbox mais próxima da mira", config->aa_closest_bone != 0))
        config->aa_closest_bone = config->aa_closest_bone ? 0 : 1;
    if (toggle_row(c, "Randomizar hitbox ao adquirir alvo", config->aa_bone_random != 0))
        config->aa_bone_random = config->aa_bone_random ? 0 : 1;
    column_note(c, "Entrada: exclusivamente MouClass pelo driver.",
                rgba(Theme::Muted), 6.0f);
    column_divider(c);

    section_label(c, "FILTROS");
    if (toggle_row(c, "Ignorar membros do grupo", config->aa_ignore_party != 0))
        config->aa_ignore_party = config->aa_ignore_party ? 0 : 1;
    if (toggle_row(c, "Ignorar derrubados", config->aa_ignore_knocked != 0))
        config->aa_ignore_knocked = config->aa_ignore_knocked ? 0 : 1;
    if (toggle_row(c, "Ignorar civis", config->aa_ignore_civilian != 0))
        config->aa_ignore_civilian = config->aa_ignore_civilian ? 0 : 1;
    {
        const bool ignore_police = config->aa_target_police == 0;
        if (toggle_row(c, "Ignorar policiais", ignore_police))
            config->aa_target_police = ignore_police ? 1 : 0;
        const bool ignore_clan = config->aa_target_clan == 0;
        if (toggle_row(c, "Ignorar membros do mesmo clã", ignore_clan))
            config->aa_target_clan = ignore_clan ? 1 : 0;
    }
    if (toggle_row(c, "Priorizar alvo mais próximo", config->aa_closest_first != 0))
        config->aa_closest_first = config->aa_closest_first ? 0 : 1;
    if (toggle_row(c, "Verificação de visibilidade (linha de visão)", config->aa_los_on != 0))
        config->aa_los_on = config->aa_los_on ? 0 : 1;
    column_divider(c);

    section_label(c, "CALIBRAÇÃO");
    if (toggle_row(c, "Auto calibrar sensibilidade", config->aa_auto_calibrate != 0))
        config->aa_auto_calibrate = config->aa_auto_calibrate ? 0 : 1;

    static const int dpi_values[7] = { 400, 800, 1200, 1600, 2000, 2400, 3200 };
    static const char* const dpi_names[7] = {
        "400", "800", "1200", "1600", "2000", "2400", "3200"
    };
    static int dpi_sel = 1;
    if (g_combo.id != COMBO_AIM_DPI) {
        dpi_sel = 1;
        for (int i = 0; i < 7; ++i)
            if (config->aa_dpi == dpi_values[i]) { dpi_sel = i; break; }
    }
    auto dpi_changed = [](int selected) {
        BR_Config* b = g_frame.config;
        if (!b || selected < 0 || selected >= 7) return;
        const int old_dpi = b->aa_dpi > 0 ? b->aa_dpi : 800;
        b->aa_dpi = dpi_values[selected];
        int calibration = b->aa_aim_cal * old_dpi / b->aa_dpi;
        calibration = clampi(calibration, 10, 3000);
        b->aa_aim_cal = calibration;
    };
    combo_row(c, COMBO_AIM_DPI, "DPI do mouse", dpi_names, 7, &dpi_sel, dpi_changed);

    {
        const float button_top = c.y;
        const float button_h = 34.0f;
        const float button_w = 116.0f;
        if (draw_action_button_at(c.x, button_top, c.x + button_w,
                                  button_top + button_h, "Recalibrar", kIconRefresh)) {
            const int dpi = config->aa_dpi > 0 ? config->aa_dpi : 800;
            config->aa_aim_cal = clampi(500 * 800 / dpi, 100, 2000);
        }
        char cal_text[64] = {};
        snprintf(cal_text, sizeof(cal_text), "Cal atual: %d (auto)", config->aa_aim_cal);
        draw_text(ui_font(), small_px(), c.x + button_w + 10.0f, button_top,
                  c.right, button_top + button_h, rgba(Theme::SubText), cal_text, 0);
        c.y += button_h + 8.0f;
    }
    column_note(c,
        "A calibração adaptativa aprende a contagem por grau a partir do consumo "
        "confirmado pelo driver.", rgba(Theme::SubText), 10.0f);

    end_scroll_column(c.y - base.y + 12.0f);

    Col r;
    r.x = g_frame.origin.x + kRightX;
    r.right = g_frame.origin.x + kRightRight;
    r.y = g_frame.origin.y + kContentTop + 4.0f;
    draw_aim_mannequin_card(r, config);
}

ImVec2 esp_text_size(ImFont* font, float size, const char* text) {
    if (!font) return ImVec2(0.0f, 0.0f);
    return font->CalcTextSizeA(size, 4096.0f, 0.0f, text);
}

struct PreviewJoint {
    float x;
    float y;
    int parent;
};

// The 22 canonical body joints used by the real ESP skeleton
// (rr_body_joints.h / rr_cham_model.h), mapped onto the bundled character
// artwork in normalised image coordinates.
const PreviewJoint kPreviewSkeleton[] = {
    { 0.4940f, 0.5050f, -1 },  // M_spine_1
    { 0.4940f, 0.3950f,  0 },  // M_spine_2
    { 0.4940f, 0.2750f,  1 },  // M_spine_3
    { 0.4950f, 0.1650f,  2 },  // M_neck
    { 0.4930f, 0.1000f,  3 },  // M_head_1
    { 0.4920f, 0.0400f,  4 },  // M_head_2
    { 0.3740f, 0.2150f,  2 },  // L_arm_0
    { 0.3320f, 0.3000f,  6 },  // L_arm_1
    { 0.2915f, 0.3850f,  7 },  // L_arm_2
    { 0.2490f, 0.5050f,  8 },  // L_arm_3
    { 0.6140f, 0.2150f,  2 },  // R_arm_0
    { 0.6560f, 0.3000f, 10 },  // R_arm_1
    { 0.6965f, 0.3850f, 11 },  // R_arm_2
    { 0.7390f, 0.5050f, 12 },  // R_arm_3
    { 0.4030f, 0.5150f,  0 },  // L_leg_1
    { 0.3870f, 0.6720f, 14 },  // L_leg_2
    { 0.3540f, 0.8750f, 15 },  // L_leg_3
    { 0.3220f, 0.9600f, 16 },  // L_foot_1
    { 0.5850f, 0.5150f,  0 },  // R_leg_1
    { 0.5890f, 0.6720f, 18 },  // R_leg_2
    { 0.6160f, 0.8750f, 19 },  // R_leg_3
    { 0.6480f, 0.9550f, 20 }   // R_foot_1
};
constexpr int kPreviewSkeletonCount =
    (int)(sizeof(kPreviewSkeleton) / sizeof(kPreviewSkeleton[0]));
constexpr int kPreviewHeadJoint = 4;
constexpr float kPreviewHeadTop = 0.012f;
constexpr float kPreviewFeetBottom = 0.982f;
constexpr float kPreviewBodyCenterX = 0.489f;

// Mirrors health_bar_color() in rr_draw.c so the preview bar matches the game.
ImU32 preview_health_color(float ratio) {
    const float low[3] = { 242.0f, 77.0f, 71.0f };
    const float mid[3] = { 245.0f, 204.0f, 64.0f };
    const float high[3] = { 92.0f, 219.0f, 115.0f };
    const float* a = low;
    const float* b = mid;
    float t = 0.0f;
    if (ratio < 0.30f) {
        t = ratio / 0.30f;
    } else if (ratio < 0.60f) {
        a = mid;
        b = high;
        t = (ratio - 0.30f) / 0.30f;
    } else {
        a = b = high;
        t = 0.0f;
    }
    const int r = (int)(a[0] + (b[0] - a[0]) * t + 0.5f);
    const int g = (int)(a[1] + (b[1] - a[1]) * t + 0.5f);
    const int bl = (int)(a[2] + (b[2] - a[2]) * t + 0.5f);
    return IM_COL32(r, g, bl, 255);
}

// In-game ESP labels are drawn with a dark outline for readability.
void draw_outlined_centered_text(ImFont* font, float size, float center_x,
                                 float top, ImU32 color, const char* text) {
    if (!font || !text || !text[0]) return;
    const ImVec2 ts = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text);
    const ImVec2 pos(center_x - ts.x * 0.5f, top);
    const ImU32 outline = IM_COL32(8, 6, 8, 215);
    const float offset = std::max(1.0f, size * 0.09f);
    g_frame.draw->AddText(font, size, ImVec2(pos.x - offset, pos.y), outline, text);
    g_frame.draw->AddText(font, size, ImVec2(pos.x + offset, pos.y), outline, text);
    g_frame.draw->AddText(font, size, ImVec2(pos.x, pos.y - offset), outline, text);
    g_frame.draw->AddText(font, size, ImVec2(pos.x, pos.y + offset), outline, text);
    g_frame.draw->AddText(font, size, pos, color, text);
}

// Corner-only box matching corner_box() in rr_draw.c (the in-game ESP box
// never draws the full rectangle).
void draw_corner_box(float left, float top, float right, float bottom,
                     ImU32 color, float stroke) {
    float cx = (right - left) * 0.28f;
    float cy = (bottom - top) * 0.28f;
    if (cx < 3.0f) cx = 3.0f;
    if (cy < 3.0f) cy = 3.0f;
    ImDrawList* draw = g_frame.draw;
    draw->AddLine(ImVec2(left, top), ImVec2(left + cx, top), color, stroke);
    draw->AddLine(ImVec2(left, top), ImVec2(left, top + cy), color, stroke);
    draw->AddLine(ImVec2(right, top), ImVec2(right - cx, top), color, stroke);
    draw->AddLine(ImVec2(right, top), ImVec2(right, top + cy), color, stroke);
    draw->AddLine(ImVec2(left, bottom), ImVec2(left + cx, bottom), color, stroke);
    draw->AddLine(ImVec2(left, bottom), ImVec2(left, bottom - cy), color, stroke);
    draw->AddLine(ImVec2(right, bottom), ImVec2(right - cx, bottom), color, stroke);
    draw->AddLine(ImVec2(right, bottom), ImVec2(right, bottom - cy), color, stroke);
}

void draw_visual_preview_card(Col& r, BR_Config* config) {
    const float top = r.y;
    const float bottom = top + 210.0f;
    draw_panel(r.x, top, r.right, bottom);
    draw_text(ui_font(), tiny_px(), r.x + 14.0f, top + 8.0f, r.right - 100.0f,
              top + 24.0f, rgba(Theme::Muted), "PRÉVIA DO ESP", 0);

    const bool active = config->enabled != 0;
    const ImU32 state_color = active ? rgba(Theme::Success) : rgba(Theme::Muted);
    fill_round(r.right - 96.0f, top + 8.0f, r.right - 14.0f, top + 24.0f, 8.0f,
               with_alpha(state_color, 0.14f));
    draw_text(ui_font(), tiny_px(), r.right - 96.0f, top + 8.0f, r.right - 14.0f,
              top + 24.0f, state_color, active ? "ATIVO" : "DESATIVADO", 1);

    if (!active) {
        draw_text(ui_font(), small_px(), r.x + 14.0f, top + 92.0f, r.right - 14.0f,
                  top + 112.0f, rgba(Theme::SubText), "ESP DESATIVADO", 1);
        return;
    }

    const float aspect = character_aspect();
    const float image_h = 112.0f;
    const float image_w = image_h * aspect;
    const float center_x = r.x + r.w() * 0.5f;
    const ImVec2 image_min(center_x - image_w * 0.5f, top + 56.0f);
    const ImVec2 image_max(image_min.x + image_w, image_min.y + image_h);
    const BR_MenuAssets& a = g_frame.context->assets;
    const ImU32 accent = IM_COL32(config->color[0].rgb[0], config->color[0].rgb[1],
                                  config->color[0].rgb[2], 255);

    auto point = [&](float x, float y) {
        return ImVec2(image_min.x + image_w * x, image_min.y + image_h * y);
    };

    // Character artwork, with the ESP cham highlight when the silhouette option
    // is enabled: a translucent player-colour wash over the mesh (matching
    // mesh_highlight()) plus a faint outer halo so it reads in the preview.
    if (config->cham_on && a.character_silhouette) {
        const float grow = 2.2f;
        g_frame.draw->AddImage(a.character_silhouette,
            ImVec2(image_min.x - grow, image_min.y - grow),
            ImVec2(image_max.x + grow, image_max.y + grow),
            ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), with_alpha(accent, 0.34f));
        draw_character_or_placeholder(image_min, image_max, IM_COL32(255, 255, 255, 235));
        g_frame.draw->AddImage(a.character_silhouette, image_min, image_max,
            ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), with_alpha(accent, 0.42f));
    } else {
        draw_character_or_placeholder(image_min, image_max, IM_COL32(255, 255, 255, 235));
    }

    // Box geometry follows rr_draw.c: height from head to feet, width
    // 0.52 * height + horizontal head/feet offset.
    const float head_top = image_min.y + image_h * kPreviewHeadTop;
    const float feet_bottom = image_min.y + image_h * kPreviewFeetBottom;
    const float box_h = std::max(4.0f, feet_bottom - head_top);
    const float box_w = box_h * 0.52f + fabsf(0.493f - 0.485f) * image_w;
    const float box_center_x = image_min.x + image_w * kPreviewBodyCenterX;
    const float box_left = box_center_x - box_w * 0.5f;
    const float box_right = box_center_x + box_w * 0.5f;
    const float box_top = head_top;
    const float box_bottom = feet_bottom;
    const float line_w = (float)clampi(config->line_w, 1, 4);

    if (config->show_box)
        draw_corner_box(box_left, box_top, box_right, box_bottom, accent, line_w);

    if (config->show_health) {
        const float ratio = 0.72f;
        const float bar_w = 4.0f;
        const float bar_x = box_left - 8.0f;
        g_frame.draw->AddRectFilled(ImVec2(bar_x - 1.0f, box_top - 1.0f),
            ImVec2(bar_x + bar_w + 1.0f, box_bottom + 1.0f), IM_COL32(8, 10, 14, 235));
        g_frame.draw->AddRectFilled(ImVec2(bar_x, box_top),
            ImVec2(bar_x + bar_w, box_bottom), IM_COL32(54, 57, 65, 230));
        const float fill_h = box_h * ratio;
        if (fill_h >= 1.0f) {
            g_frame.draw->AddRectFilled(ImVec2(bar_x, box_bottom - fill_h),
                ImVec2(bar_x + bar_w, box_bottom), preview_health_color(ratio));
        }
        g_frame.draw->AddRect(ImVec2(bar_x - 0.5f, box_top - 0.5f),
            ImVec2(bar_x + bar_w + 0.5f, box_bottom + 0.5f),
            IM_COL32(220, 224, 232, 210), 0.0f, 0, 1.0f);
    }

    if (config->show_armor) {
        const float armor_w = 4.0f;
        const float armor_x = box_right + 4.0f;
        g_frame.draw->AddRectFilled(ImVec2(armor_x - 1.0f, box_top - 1.0f),
            ImVec2(armor_x + armor_w + 1.0f, box_bottom + 1.0f), IM_COL32(8, 10, 14, 235));
        g_frame.draw->AddRectFilled(ImVec2(armor_x, box_top),
            ImVec2(armor_x + armor_w, box_bottom),
            IM_COL32(config->color[9].rgb[0], config->color[9].rgb[1],
                     config->color[9].rgb[2], 255));
        g_frame.draw->AddRect(ImVec2(armor_x - 0.5f, box_top - 0.5f),
            ImVec2(armor_x + armor_w + 0.5f, box_bottom + 0.5f),
            IM_COL32(220, 224, 232, 210), 0.0f, 0, 1.0f);
    }

    if (config->show_head) {
        const float radius = clampf(box_w * 0.11f, 2.0f, 9.0f);
        const ImVec2 head = point(kPreviewSkeleton[kPreviewHeadJoint].x,
                                  kPreviewSkeleton[kPreviewHeadJoint].y);
        g_frame.draw->AddCircleFilled(head, radius, accent, 20);
    }

    if (config->show_skeleton) {
        for (int index = 0; index < kPreviewSkeletonCount; ++index) {
            const int parent = kPreviewSkeleton[index].parent;
            if (parent < 0) continue;
            g_frame.draw->AddLine(
                point(kPreviewSkeleton[parent].x, kPreviewSkeleton[parent].y),
                point(kPreviewSkeleton[index].x, kPreviewSkeleton[index].y),
                accent, line_w);
        }
    }

    const float preview_scale = clampf((float)config->esp_font_scale / 100.0f,
                                       0.75f, 1.50f);
    const float name_px = clampf((float)config->esp_name_size * preview_scale * 0.80f,
                                 7.0f, 14.0f);
    const float badge_px = clampf((float)config->esp_badge_size * preview_scale * 0.80f,
                                  6.5f, 12.0f);
    const float info_px = clampf((float)config->esp_info_size * preview_scale * 0.80f,
                                 6.5f, 11.0f);
    ImFont* preview_font = esp_font(config);
    const ImU32 dist_color = IM_COL32(config->color[8].rgb[0], config->color[8].rgb[1],
                                      config->color[8].rgb[2], 255);
    const ImU32 hp_color = IM_COL32(config->color[6].rgb[0], config->color[6].rgb[1],
                                    config->color[6].rgb[2], 255);

    if (config->show_name) {
        const char* name = "NOME DO JOGADOR";
        const float name_height = name_px * 1.15f;
        const float name_top = box_top - 2.0f - name_height;
        draw_outlined_centered_text(preview_font, name_px, center_x, name_top,
                                    IM_COL32(255, 255, 255, 255), name);
        const char* role = "POLICIAL";
        const ImVec2 role_size = esp_text_size(preview_font, badge_px, role);
        const float badge_w = role_size.x + 10.0f;
        const float badge_h = badge_px + 5.0f;
        const float badge_left = center_x - badge_w * 0.5f;
        const float badge_bottom = name_top - 1.0f;
        const float badge_top = badge_bottom - badge_h;
        const float badge_radius = std::min(8.5f, badge_h * 0.5f);
        const ImU32 role_color = IM_COL32(55, 126, 202, 255);
        fill_round(badge_left, badge_top, badge_left + badge_w, badge_bottom,
                   badge_radius, with_alpha(role_color, 0.80f));
        stroke_round(badge_left, badge_top, badge_left + badge_w, badge_bottom,
                     badge_radius, with_alpha(role_color, 0.94f), 1.0f);
        draw_text(preview_font, badge_px, badge_left, badge_top, badge_left + badge_w,
                  badge_bottom, IM_COL32(250, 248, 248, 255), role, 1);
    }

    // Labels below the box follow the real draw order: distance, weapon icon,
    // then HP text.
    float label_y = box_bottom + 2.0f;
    if (config->show_distance) {
        draw_outlined_centered_text(preview_font, info_px, center_x, label_y,
                                    dist_color, "25 m");
        label_y += info_px * 1.15f + 1.0f;
    }
    if (config->show_weapon) {
        const float icon_h = clampf((float)config->esp_weapon_icon_size * 0.72f,
                                    10.0f, 24.0f);
        if (a.weapon_preview && a.weapon_preview_height) {
            const float icon_w = icon_h * (float)a.weapon_preview_width /
                                 (float)a.weapon_preview_height;
            g_frame.draw->AddImage(a.weapon_preview,
                ImVec2(center_x - icon_w * 0.5f, label_y),
                ImVec2(center_x + icon_w * 0.5f, label_y + icon_h));
        } else {
            draw_outlined_centered_text(preview_font, info_px, center_x, label_y,
                IM_COL32(config->color[7].rgb[0], config->color[7].rgb[1],
                         config->color[7].rgb[2], 255), "KL-545");
        }
        label_y += icon_h + 1.0f;
    }
    if (config->show_health) {
        draw_outlined_centered_text(preview_font, info_px, center_x, label_y,
                                    hp_color, "HP: 72");
    }
}

void page_visual(BR_Config* config) {
    draw_page_header("Visual", "ESP e aparência do overlay");

    ImVec2 base;
    Col c;
    begin_scroll_column("##visual_left", kLeftX, kContentTop, kLeftRight - kLeftX,
                        kContentBottom - kContentTop, base, c);

    section_label(c, "ELEMENTOS NA TELA");
    if (toggle_row(c, "Ativar ESP", config->enabled != 0))
        config->enabled = config->enabled ? 0 : 1;
    if (toggle_row(c, "Caixas", config->show_box != 0))
        config->show_box = config->show_box ? 0 : 1;
    if (toggle_row(c, "Esqueleto", config->show_skeleton != 0))
        config->show_skeleton = config->show_skeleton ? 0 : 1;
    if (toggle_row(c, "Nomes e etiquetas de função", config->show_name != 0))
        config->show_name = config->show_name ? 0 : 1;
    if (toggle_row(c, "Ícone da arma", config->show_weapon != 0))
        config->show_weapon = config->show_weapon ? 0 : 1;
    slider_row(c, "Tamanho do ícone da arma", &config->esp_weapon_icon_size, 8, 48, " px");
    if (toggle_row(c, "Distância", config->show_distance != 0))
        config->show_distance = config->show_distance ? 0 : 1;
    if (toggle_row(c, "Colete", config->show_armor != 0))
        config->show_armor = config->show_armor ? 0 : 1;
    if (toggle_row(c, "Barra de vida e HP", config->show_health != 0))
        config->show_health = config->show_health ? 0 : 1;
    if (toggle_row(c, "Marcador de cabeça", config->show_head != 0))
        config->show_head = config->show_head ? 0 : 1;
    if (toggle_row(c, "Exibir meu personagem", config->show_self != 0))
        config->show_self = config->show_self ? 0 : 1;
    if (toggle_row(c, "Silhueta do personagem", config->cham_on != 0))
        config->cham_on = config->cham_on ? 0 : 1;
    if (toggle_row(c, "Contorno de veículos", config->vehicle_chams != 0))
        config->vehicle_chams = config->vehicle_chams ? 0 : 1;
    column_divider(c);

    section_label(c, "FILTROS");
    {
        const bool hide_clan = config->show_clan == 0;
        if (toggle_row(c, "Ocultar jogadores do mesmo clã no ESP", hide_clan))
            config->show_clan = hide_clan ? 1 : 0;
    }
    if (toggle_row(c, "Ocultar membros do grupo no ESP", config->esp_ignore_party != 0))
        config->esp_ignore_party = config->esp_ignore_party ? 0 : 1;
    column_note(c,
        "O filtro de grupo usa a composição verificada do grupo, "
        "independentemente das tags de clã.", rgba(Theme::SubText), 6.0f);
    if (toggle_row(c, "Incluir policiais", config->show_police != 0))
        config->show_police = config->show_police ? 0 : 1;
    slider_meters_row(c, "Alcance máximo", &config->max_distance, 0, 10000);
    slider_meters_row(c, "Alcance do esqueleto", &config->skel_distance, 0, 10000);
    slider_row(c, "Espessura das linhas", &config->line_w, 1, 4, " px");

    end_scroll_column(c.y - base.y + 12.0f);

    Col r;
    r.x = g_frame.origin.x + kRightX;
    r.right = g_frame.origin.x + kRightRight;
    r.y = g_frame.origin.y + kContentTop + 4.0f;
    draw_visual_preview_card(r, config);

    ImVec2 right_base;
    Col rc;
    begin_scroll_column("##visual_right", kRightX, kContentTop + 220.0f,
                        kRightRight - kRightX,
                        kContentBottom - (kContentTop + 220.0f), right_base, rc);
    section_label(rc, "TIPOGRAFIA E DIMENSÕES");
    static const char* const esp_fonts[5] = {
        "TT Norms", "Segoe UI", "Arial", "Tahoma", "Consolas"
    };
    combo_row(rc, COMBO_ESP_FONT, "Fonte do ESP", esp_fonts, 5,
              &config->esp_font_family);
    slider_row(rc, "Escala geral do texto", &config->esp_font_scale, 75, 150, "%");
    slider_row(rc, "Tamanho dos nomes", &config->esp_name_size, 6, 30, " px");
    slider_row(rc, "Tamanho das etiquetas", &config->esp_badge_size, 6, 24, " px");
    slider_row(rc, "Tamanho dos detalhes", &config->esp_info_size, 6, 24, " px");
    column_note(rc, "A prévia acima usa as cores e os tamanhos atuais.",
                rgba(Theme::SubText), 8.0f);
    end_scroll_column(rc.y - right_base.y + 12.0f);
}

void draw_radar_preview_card(Col& r, BR_Config* config) {
    const float top = r.y;
    const float bottom = top + 160.0f;
    draw_panel(r.x, top, r.right, bottom);
    draw_text(ui_font(), tiny_px(), r.x + 14.0f, top + 8.0f, r.right - 100.0f,
              top + 24.0f, rgba(Theme::Muted), "PRÉVIA DO RADAR", 0);

    const bool active = config->radar_on != 0;
    const ImU32 state_color = active ? rgba(Theme::Success) : rgba(Theme::Muted);
    fill_round(r.right - 96.0f, top + 8.0f, r.right - 14.0f, top + 24.0f, 8.0f,
               with_alpha(state_color, 0.14f));
    draw_text(ui_font(), tiny_px(), r.right - 96.0f, top + 8.0f, r.right - 14.0f,
              top + 24.0f, state_color, active ? "ATIVO" : "DESATIVADO", 1);

    const ImVec2 center(r.x + r.w() * 0.5f, top + 88.0f);
    const float radius = 56.0f;
    g_frame.draw->AddCircleFilled(center, radius, rgba(0x0B0D11), 48);
    g_frame.draw->AddCircle(center, radius, rgba(Theme::Track), 48, 1.2f);
    g_frame.draw->AddCircle(center, radius * 0.5f, rgba(Theme::Line), 40, 1.0f);
    g_frame.draw->AddLine(ImVec2(center.x - radius, center.y),
                          ImVec2(center.x + radius, center.y), rgba(Theme::LineSoft), 1.0f);
    g_frame.draw->AddLine(ImVec2(center.x, center.y - radius),
                          ImVec2(center.x, center.y + radius), rgba(Theme::LineSoft), 1.0f);

    if (active) {
        g_frame.draw->AddCircle(center, radius * 0.44f, accent_color(0.14f), 40, 1.0f);
        struct Blip { float x, y; int color_slot; float size; };
        static const Blip blips[] = {
            { -0.46f, -0.34f, 1, 2.8f }, { 0.52f, 0.28f, 1, 2.6f },
            { -0.54f, 0.46f, 2, 2.4f }, { 0.34f, -0.54f, 3, 2.5f },
            { 0.16f, 0.64f, 11, 2.2f }, { -0.18f, -0.66f, 10, 2.2f },
            { 0.68f, -0.10f, 11, 2.0f }
        };
        for (const Blip& blip : blips) {
            const ImVec2 p(center.x + blip.x * radius, center.y + blip.y * radius);
            const unsigned char* c = config->color[blip.color_slot].rgb;
            const ImU32 color = IM_COL32(c[0], c[1], c[2], 255);
            g_frame.draw->AddCircleFilled(p, blip.size + 2.0f, with_alpha(color, 0.18f), 16);
            g_frame.draw->AddCircleFilled(p, blip.size, color, 16);
        }
        g_frame.draw->AddCircleFilled(center, 3.2f, accent_color(1.0f), 16);
        g_frame.draw->AddCircle(center, 5.0f, with_alpha(rgba(Theme::White), 0.75f), 20, 1.0f);
        g_frame.draw->AddLine(ImVec2(center.x, center.y - 5.0f),
                              ImVec2(center.x, center.y - 11.0f),
                              accent_color(0.9f), 1.4f);
        char range_text[24] = {};
        snprintf(range_text, sizeof(range_text), "%d m", config->radar_range);
        draw_text(ui_font(), tiny_px(), center.x - 34.0f, top + 131.0f,
                  center.x + 34.0f, top + 145.0f, rgba(Theme::SubText), range_text, 1);
    } else {
        draw_text(ui_font(), tiny_px(), center.x - 56.0f, center.y - 8.0f,
                  center.x + 56.0f, center.y + 8.0f, rgba(Theme::SubText),
                  "RADAR DESATIVADO", 1);
    }
}

void page_world(BR_Config* config) {
    draw_page_header("Mundo", "Radar, marcadores e saque");

    ImVec2 base;
    Col c;
    begin_scroll_column("##world_left", kLeftX, kContentTop, kLeftRight - kLeftX,
                        kContentBottom - kContentTop, base, c);
    section_label(c, "RADAR");
    if (toggle_row(c, "Ativar radar", config->radar_on != 0))
        config->radar_on = config->radar_on ? 0 : 1;
    slider_row(c, "Alcance", &config->radar_range, 25, 500, " m");
    if (toggle_row(c, "Mostrar marcadores do mundo", config->radar_world != 0))
        config->radar_world = config->radar_world ? 0 : 1;
    column_divider(c);

    section_label(c, "MARCADORES");
    if (toggle_row(c, "Itens soltos", config->show_loot != 0))
        config->show_loot = config->show_loot ? 0 : 1;
    if (toggle_row(c, "Pontos de saque", config->show_loot_nodes != 0))
        config->show_loot_nodes = config->show_loot_nodes ? 0 : 1;
    if (toggle_row(c, "Contêineres", config->show_containers != 0))
        config->show_containers = config->show_containers ? 0 : 1;
    if (toggle_row(c, "Portas", config->show_doors != 0))
        config->show_doors = config->show_doors ? 0 : 1;
    if (toggle_row(c, "Itens derrubados", config->show_dropped_loot != 0))
        config->show_dropped_loot = config->show_dropped_loot ? 0 : 1;
    if (toggle_row(c, "Saque de veículos", config->show_vehicle_loot != 0))
        config->show_vehicle_loot = config->show_vehicle_loot ? 0 : 1;
    if (toggle_row(c, "Veículos", config->show_vehicle_markers != 0))
        config->show_vehicle_markers = config->show_vehicle_markers ? 0 : 1;
    if (toggle_row(c, "Ocupantes de veículos", config->show_vehicle_occupants != 0))
        config->show_vehicle_occupants = config->show_vehicle_occupants ? 0 : 1;
    end_scroll_column(c.y - base.y + 12.0f);

    Col r;
    r.x = g_frame.origin.x + kRightX;
    r.right = g_frame.origin.x + kRightRight;
    r.y = g_frame.origin.y + kContentTop + 4.0f;
    draw_radar_preview_card(r, config);

    ImVec2 right_base;
    Col rc;
    begin_scroll_column("##world_right", kRightX, kContentTop + 174.0f,
                        kRightRight - kRightX,
                        kContentBottom - (kContentTop + 174.0f), right_base, rc);
    section_label(rc, "FILTROS DE SAQUE");
    if (toggle_row(rc, "Sem raridade identificada", config->loot_tier_none != 0))
        config->loot_tier_none = config->loot_tier_none ? 0 : 1;
    if (toggle_row(rc, "Comum", config->loot_tier_common != 0))
        config->loot_tier_common = config->loot_tier_common ? 0 : 1;
    if (toggle_row(rc, "Incomum", config->loot_tier_uncommon != 0))
        config->loot_tier_uncommon = config->loot_tier_uncommon ? 0 : 1;
    if (toggle_row(rc, "Raro", config->loot_tier_rare != 0))
        config->loot_tier_rare = config->loot_tier_rare ? 0 : 1;
    if (toggle_row(rc, "Épico", config->loot_tier_epic != 0))
        config->loot_tier_epic = config->loot_tier_epic ? 0 : 1;
    if (toggle_row(rc, "Lendário", config->loot_tier_legendary != 0))
        config->loot_tier_legendary = config->loot_tier_legendary ? 0 : 1;
    if (toggle_row(rc, "Exótico", config->loot_tier_exotic != 0))
        config->loot_tier_exotic = config->loot_tier_exotic ? 0 : 1;
    column_divider(rc);
    if (toggle_row(rc, "Exibir estado agachado", config->show_crouch != 0))
        config->show_crouch = config->show_crouch ? 0 : 1;
    end_scroll_column(rc.y - right_base.y + 12.0f);
}

void page_colors(BR_Config* config) {
    draw_page_header("Cores", "Paleta do overlay");
    static const char* const names[BR_COLOR_COUNT] = {
        "Principal", "Criminoso", "Aliado", "Policial", "Neutro",
        "Eliminado", "Nome e vida", "Arma", "Distância", "Colete",
        "Veículo", "Saque comum", "Saque raro", "Saque épico", "FOV"
    };
    Col left;
    left.x = g_frame.origin.x + kLeftX;
    left.right = g_frame.origin.x + kLeftRight;
    left.y = g_frame.origin.y + kContentTop + 4.0f;
    section_label(left, "CORES DO ESP");
    for (int i = 0; i < 8; ++i) color_row(left, names[i], i, config);

    Col right;
    right.x = g_frame.origin.x + kRightX;
    right.right = g_frame.origin.x + kRightRight;
    right.y = g_frame.origin.y + kContentTop + 4.0f;
    section_label(right, "CORES ADICIONAIS");
    for (int i = 8; i < BR_COLOR_COUNT; ++i) color_row(right, names[i], i, config);

    const float panel_top = right.y + 8.0f;
    const float panel_bottom = panel_top + 58.0f;
    draw_panel(right.x, panel_top, right.right, panel_bottom);
    draw_icon(kIconInfo, right.x + 12.0f, panel_top, right.x + 40.0f, panel_bottom,
              rgba(Theme::Muted), icon_px());
    draw_wrapped(ui_font(), tiny_px(), right.x + 46.0f, panel_top + 10.0f,
                 right.right - 12.0f, rgba(Theme::SubText),
                 "Clique em uma cor para abrir o seletor HSV. A cor Principal define o "
                 "destaque do ESP; o menu usa o vermelho Brasa.");
}

static const char* account_plan_label(const char* plan) {
    if (!plan || !plan[0]) return "Não informado";
    if (!_stricmp(plan, "permanent") || !_stricmp(plan, "lifetime")) return "Permanente";
    if (!_stricmp(plan, "admin")) return "Administrador";
    if (!_stricmp(plan, "standard")) return "Padrão";
    if (!_stricmp(plan, "30d")) return "30 dias";
    if (!_stricmp(plan, "7d")) return "7 dias";
    if (!_stricmp(plan, "1d")) return "1 dia";
    return plan;
}

void draw_account_card(Col& c) {
    const float top = c.y;
    const float bottom = top + 136.0f;
    draw_panel(c.x, top, c.right, bottom);
    draw_text(ui_font(), tiny_px(), c.x + 14.0f, top + 8.0f, c.right - 14.0f,
              top + 24.0f, rgba(Theme::Muted), "MINHA CONTA", 0);

    const BR_MenuAssets& a = g_frame.context->assets;
    const ImVec2 av_min(c.x + 14.0f, top + 32.0f);
    const ImVec2 av_max(av_min.x + 44.0f, av_min.y + 44.0f);
    if (a.account_avatar) {
        g_frame.draw->AddImageRounded(a.account_avatar, av_min, av_max,
                                      ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f),
                                      IM_COL32(255, 255, 255, 255), 22.0f);
    } else {
        g_frame.draw->AddCircleFilled(ImVec2(av_min.x + 22.0f, av_min.y + 22.0f),
                                      22.0f, rgba(0x242832), 32);
        char initial[2] = { 'B', 0 };
        if (g_account_name[0] >= 'a' && g_account_name[0] <= 'z')
            initial[0] = (char)(g_account_name[0] - ('a' - 'A'));
        else if (g_account_name[0] >= 'A' && g_account_name[0] <= 'Z')
            initial[0] = g_account_name[0];
        draw_text(bold_font(), 16.0f, av_min.x, av_min.y, av_max.x, av_max.y,
                  rgba(Theme::White), initial, 1);
    }
    g_frame.draw->AddCircle(ImVec2(av_min.x + 22.0f, av_min.y + 22.0f), 22.0f,
                            accent_color(0.85f), 32, 1.4f);

    const float text_x = av_max.x + 10.0f;
    draw_text(ui_font(), text_px(), text_x, top + 30.0f, c.right - 12.0f, top + 48.0f,
              g_account_name[0] ? rgba(Theme::Text) : rgba(Theme::SubText),
              g_account_name[0] ? g_account_name : "Desconhecido", 0);
    char plan_text[128] = {};
    snprintf(plan_text, sizeof(plan_text), "Plano: %s",
             account_plan_label(g_account_plan));
    draw_text(ui_font(), tiny_px(), text_x, top + 48.0f, c.right - 12.0f, top + 62.0f,
              rgba(Theme::SubText), plan_text, 0);
    const bool plan_unlimited = !_stricmp(g_account_plan, "permanent") ||
                                !_stricmp(g_account_plan, "lifetime") ||
                                !_stricmp(g_account_plan, "admin");
    char days_text[96] = {};
    if (plan_unlimited) {
        draw_text(ui_font(), tiny_px(), text_x, top + 63.0f, c.right - 12.0f, top + 77.0f,
                  rgba(Theme::Success), "Sem expiração", 0);
    } else if (g_account_days >= 0) {
        snprintf(days_text, sizeof(days_text), "%d dia%s restante%s",
                 g_account_days, g_account_days == 1 ? "" : "s",
                 g_account_days == 1 ? "" : "s");
        draw_text(ui_font(), tiny_px(), text_x, top + 63.0f, c.right - 12.0f, top + 77.0f,
                  rgba(Theme::Success), days_text, 0);
    } else {
        draw_text(ui_font(), tiny_px(), text_x, top + 63.0f, c.right - 12.0f, top + 77.0f,
                  rgba(Theme::SubText), "Prazo não informado", 0);
    }
    draw_text(ui_font(), tiny_px(), c.x + 14.0f, top + 82.0f, c.right - 14.0f,
              top + 94.0f, rgba(Theme::Muted), "Conta vinculada ao Discord.", 0);
    if (draw_action_button_at(c.x + 14.0f, top + 98.0f, c.right - 14.0f, top + 128.0f,
                              "Atualizar conta", kIconRefresh)) {
        if (g_frame.context->refresh_account) g_frame.context->refresh_account();
    }
    c.y = bottom + 10.0f;
}

void draw_status_box(Col& c) {
    if (!g_status_text[0]) return;
    const ImU32 color = g_status_ok ? rgba(Theme::Success) : rgba(Theme::Danger);
    const float top = c.y;
    const float bottom = top + 34.0f;
    fill_round(c.x, top, c.right, bottom, 5.0f, with_alpha(color, 0.10f));
    stroke_round(c.x, top, c.right, bottom, 5.0f, with_alpha(color, 0.52f), 1.0f);
    draw_icon(g_status_ok ? kIconCheck : kIconInfo, c.x + 8.0f, top, c.x + 36.0f,
              bottom, color, icon_px() * 0.88f);
    draw_text(ui_font(), small_px(), c.x + 42.0f, top, c.right - 10.0f, bottom,
              color, g_status_text, 0);
    c.y = bottom + 8.0f;
}

void page_settings(BR_Config* config) {
    draw_page_header("Configurações", "Conta, interface e diagnóstico");
    const BR_MenuContext* ctx = g_frame.context;

    ImVec2 base;
    Col c;
    begin_scroll_column("##settings_left", kLeftX, kContentTop, kLeftRight - kLeftX,
                        kContentBottom - kContentTop, base, c);
    draw_account_card(c);

    section_label(c, "APARÊNCIA");
    slider_row(c, "Escala da fonte do menu", &config->menu_font_scale, 75, 150, "%");
    if (toggle_row(c, "Sons da interface", config->ui_sounds != 0))
        config->ui_sounds = config->ui_sounds ? 0 : 1;
    column_note(c,
        "Reproduz um som curto ao passar o mouse sobre as opções e ao ativá-las.",
        rgba(Theme::SubText), 6.0f);
    column_note(c,
        "A fonte, os tamanhos do ESP e o ícone da arma são ajustáveis na aba Visual.",
        rgba(Theme::SubText), 6.0f);
    column_divider(c);

    section_label(c, "TRANSMISSÃO");
    if (toggle_row(c, "Modo transmissão", config->streamer_mode != 0))
        config->streamer_mode = config->streamer_mode ? 0 : 1;
    column_note(c, "Exclui a janela do overlay de capturas e transmissões.",
                rgba(Theme::SubText), 6.0f);
    column_divider(c);

    section_label(c, "CONFIGURAÇÃO");
    if (action_button(c, "Salvar configuração", kIconSave)) {
        const int ok = ctx->config_save ? ctx->config_save() : 0;
        set_status(ok ? "Configuração salva." :
                       "Não foi possível salvar a configuração.", ok != 0);
    }
    if (action_button(c, "Carregar configuração", kIconRefresh)) {
        const int ok = ctx->config_load ? ctx->config_load() : 0;
        set_status(ok ? "Configuração carregada." :
                       "Nenhuma configuração salva foi encontrada.", ok != 0);
    }
    draw_status_box(c);
    column_note(c, "As alterações também são salvas automaticamente.",
                rgba(Theme::Muted), 4.0f);
    column_note(c, "Arquivo: %LOCALAPPDATA%\\BrasaCheats\\RobRun\\CoreRR.cfg",
                rgba(Theme::Muted), 10.0f);
    end_scroll_column(c.y - base.y + 12.0f);

    ImVec2 right_base;
    Col rc;
    begin_scroll_column("##settings_right", kRightX, kContentTop,
                        kRightRight - kRightX, kContentBottom - kContentTop,
                        right_base, rc);

    section_label(rc, "SESSÃO");
    {
        const float top = rc.y;
        const float bottom = top + 116.0f;
        draw_panel(rc.x, top, rc.right, bottom);
        const bool discord = ctx->discord_connected && ctx->discord_connected();
        const char* labels[5] = {
            "Personagens", "FPS do overlay", "PID do jogo", "Discord", "Entrada"
        };
        char values[5][32] = {};
        snprintf(values[0], sizeof(values[0]), "%d", config->telem_targets);
        snprintf(values[1], sizeof(values[1]), "%d", config->telem_overlay_fps);
        snprintf(values[2], sizeof(values[2]), "%d", config->telem_game_pid);
        strcpy_s(values[3], sizeof(values[3]), discord ? "Conectado" : "Aguardando");
        strcpy_s(values[4], sizeof(values[4]), "Relativa");
        for (int i = 0; i < 5; ++i) {
            const float row_top = top + 12.0f + i * 20.0f;
            draw_text(ui_font(), small_px(), rc.x + 14.0f, row_top, rc.right - 110.0f,
                      row_top + 18.0f, rgba(Theme::SubText), labels[i], 0);
            ImU32 value_color = rgba(Theme::Text);
            if (i == 3) value_color = discord ? rgba(Theme::Success) : rgba(Theme::Muted);
            draw_text(ui_font(), small_px(), rc.right - 110.0f, row_top, rc.right - 14.0f,
                      row_top + 18.0f, value_color, values[i], 2);
        }
        rc.y = bottom + 10.0f;
    }
    column_divider(rc);

    section_label(rc, "DIAGNÓSTICO");
    {
        const char* drv_state = ctx->driver_state ? ctx->driver_state() : "INDISPONÍVEL";
        if (!drv_state) drv_state = "INDISPONÍVEL";
        const bool mismatch = strcmp(drv_state, "BUILD_MISMATCH") == 0;
        const bool dead = strcmp(drv_state, "NO_DRIVER") == 0 || mismatch;
        const ImU32 state_color = dead ? rgba(Theme::Danger) : rgba(Theme::Success);
        const float top = rc.y;
        const float bottom = top + (mismatch ? 114.0f : 92.0f);
        draw_panel(rc.x, top, rc.right, bottom);
        draw_text(ui_font(), tiny_px(), rc.x + 14.0f, top + 8.0f, rc.right - 14.0f,
                  top + 22.0f, rgba(Theme::Muted), "Driver", 0);
        draw_text(ui_font(), small_px(), rc.x + 14.0f, top + 24.0f, rc.right - 14.0f,
                  top + 42.0f, state_color, drv_state, 0);
        float button_top = top + 50.0f;
        if (mismatch) {
            const unsigned build = ctx->driver_build ? ctx->driver_build() : 0;
            const unsigned expected = ctx->driver_expected_build ?
                ctx->driver_expected_build() : 0;
            char mismatch_text[128] = {};
            snprintf(mismatch_text, sizeof(mismatch_text),
                     "Driver %u, esperado %u - reinstale.", build, expected);
            draw_text(ui_font(), tiny_px(), rc.x + 14.0f, top + 44.0f, rc.right - 14.0f,
                      top + 58.0f, rgba(Theme::Danger), mismatch_text, 0);
            button_top = top + 64.0f;
        }
        if (draw_action_button_at(rc.x + 14.0f, button_top, rc.right - 14.0f,
                                  button_top + 30.0f, "Rearmar driver", kIconRefresh)) {
            if (ctx->driver_rearm) ctx->driver_rearm();
        }
        rc.y = bottom + 10.0f;
    }
    column_divider(rc);

    section_label(rc, "LOGS");
    if (action_button(rc, "Abrir pasta de logs", kIconFolder)) {
        if (ctx->open_logs) ctx->open_logs();
    }
    column_note(rc, "%LOCALAPPDATA%\\BrasaCheats\\RobRun\\aimbot.log",
                rgba(Theme::Muted), 10.0f);
    column_divider(rc);

    section_label(rc, "SOBRE");
    {
        const float top = rc.y;
        const float bottom = top + 96.0f;
        draw_panel(rc.x, top, rc.right, bottom);
        draw_text(bold_font(), text_px(), rc.x + 14.0f, top + 10.0f, rc.right - 14.0f,
                  top + 28.0f, rgba(Theme::Text), "BRASA CHEATS - EXTERNAL", 0);
        draw_text(ui_font(), tiny_px(), rc.x + 14.0f, top + 28.0f, rc.right - 14.0f,
                  top + 42.0f, rgba(Theme::Muted), "ROB RUN / OVERLAY EXTERNO", 0);
        draw_wrapped(ui_font(), tiny_px(), rc.x + 14.0f, top + 48.0f, rc.right - 14.0f,
                     rgba(Theme::SubText),
                     "Overlay externo com identidade Brasa. As alterações do menu são "
                     "salvas automaticamente em CoreRR.cfg.");
        rc.y = bottom + 10.0f;
    }
    end_scroll_column(rc.y - right_base.y + 12.0f);
}

void draw_color_picker(BR_Config* config) {
    if (!g_color.open) return;
    ImDrawList* draw = g_frame.draw;
    const float ox = g_frame.origin.x;
    const float oy = g_frame.origin.y;
    draw->AddRectFilled(ImVec2(ox, oy), ImVec2(ox + kWidth, oy + kHeight),
                        rgba(0x000000, 0.72f), 10.0f);

    const float box_w = 350.0f;
    const float box_h = 292.0f;
    const float x = ox + (kWidth - box_w) * 0.5f;
    const float y = oy + (kHeight - box_h) * 0.5f;
    draw->AddRectFilled(ImVec2(x, y), ImVec2(x + box_w, y + box_h), rgba(0x0D0E12));
    draw->AddRect(ImVec2(x, y), ImVec2(x + box_w, y + box_h), accent_color(1.0f),
                  0.0f, 1.0f);

    draw_text(bold_font(), text_px(), x + 15.0f, y + 3.0f, x + box_w - 15.0f, y + 34.0f,
              rgba(Theme::Text), "Selecionar cor", 0);
    draw_divider(x + 14.0f, x + box_w - 14.0f, y + 37.0f);

    const float palette_x = x + 18.0f;
    const float palette_y = y + 53.0f;
    const float palette_w = 265.0f;
    const float palette_h = 174.0f;
    const float hue_x = palette_x + palette_w + 10.0f;
    const float hue_w = 18.0f;

    constexpr int palette_rows = 42;
    for (int row = 0; row < palette_rows; ++row) {
        const float value = 1.0f - (float)row / (float)(palette_rows - 1);
        const float top = palette_y + palette_h * (float)row / (float)palette_rows;
        const float bottom = palette_y + palette_h * (float)(row + 1) / (float)palette_rows + 0.6f;
        const ImU32 left_color = hsv_color(g_color.hue, 0.0f, value);
        const ImU32 right_color = hsv_color(g_color.hue, 1.0f, value);
        draw->AddRectFilledMultiColor(ImVec2(palette_x, top), ImVec2(palette_x + palette_w, bottom),
                                      left_color, right_color, right_color, left_color);
    }

    constexpr int hue_steps = 90;
    for (int step = 0; step < hue_steps; ++step) {
        const float hue = (float)step / (float)(hue_steps - 1);
        const float top = palette_y + palette_h * (float)step / (float)hue_steps;
        const float bottom = palette_y + palette_h * (float)(step + 1) / (float)hue_steps + 0.6f;
        draw->AddRectFilled(ImVec2(hue_x, top), ImVec2(hue_x + hue_w, bottom),
                            hsv_color(hue, 1.0f, 1.0f));
    }

    bool palette_hover = false, palette_active = false, palette_activated = false;
    ImGui::PushID("##picker_palette");
    hit_item(ImVec2(palette_x, palette_y), ImVec2(palette_w, palette_h), true,
             &palette_hover, &palette_active, &palette_activated);
    ImGui::PopID();
    bool hue_hover = false, hue_active = false, hue_activated = false;
    ImGui::PushID("##picker_hue");
    hit_item(ImVec2(hue_x, palette_y), ImVec2(hue_w, palette_h), true,
             &hue_hover, &hue_active, &hue_activated);
    ImGui::PopID();
    if (palette_activated || hue_activated) play_click_sound();
    if (palette_active) {
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        g_color.saturation = clampf((mouse.x - palette_x) / palette_w, 0.0f, 1.0f);
        g_color.value = 1.0f - clampf((mouse.y - palette_y) / palette_h, 0.0f, 1.0f);
        update_picker_from_hsv();
        g_click_consumed = true;
    } else if (hue_active) {
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        g_color.hue = clampf((mouse.y - palette_y) / palette_h, 0.0f, 1.0f);
        update_picker_from_hsv();
        g_click_consumed = true;
    }

    const ImVec2 point(palette_x + g_color.saturation * palette_w,
                       palette_y + (1.0f - g_color.value) * palette_h);
    draw->AddCircle(point, 5.2f, rgba(0x000000), 20, 3.0f);
    draw->AddCircle(point, 5.2f, rgba(Theme::White), 20, 1.4f);

    const float hue_marker_y = palette_y + g_color.hue * palette_h;
    draw->AddRectFilled(ImVec2(hue_x - 3.0f, hue_marker_y - 2.0f),
                        ImVec2(hue_x + hue_w + 3.0f, hue_marker_y + 2.0f),
                        rgba(Theme::White));
    draw->AddRect(ImVec2(hue_x - 4.0f, hue_marker_y - 3.0f),
                  ImVec2(hue_x + hue_w + 4.0f, hue_marker_y + 3.0f),
                  rgba(0x000000), 0.0f, 1.0f);

    draw->AddRectFilled(ImVec2(x + 18.0f, y + 239.0f), ImVec2(x + 43.0f, y + 258.0f),
                        IM_COL32(g_color.working[0], g_color.working[1], g_color.working[2], 255));
    draw->AddRect(ImVec2(x + 18.0f, y + 239.0f), ImVec2(x + 43.0f, y + 258.0f),
                  with_alpha(rgba(Theme::White), 0.12f), 0.0f, 1.0f);
    char hex[16] = {};
    snprintf(hex, sizeof(hex), "#%02X%02X%02X", g_color.working[0],
             g_color.working[1], g_color.working[2]);
    draw_text(ui_font(), small_px(), x + 51.0f, y + 232.0f, x + 163.0f, y + 263.0f,
              rgba(Theme::Text), hex, 0);
    char rgb_text[48] = {};
    snprintf(rgb_text, sizeof(rgb_text), "RGB %d, %d, %d", g_color.working[0],
             g_color.working[1], g_color.working[2]);
    draw_text(ui_font(), tiny_px(), x + 51.0f, y + 250.0f, x + 190.0f, y + 265.0f,
              rgba(Theme::Muted), rgb_text, 0);

    const float button_y = y + box_h - 36.0f;
    const float cancel_x = x + box_w - 150.0f;
    const float apply_x = x + box_w - 76.0f;
    bool cancel_hover = false, apply_hover = false, cancel_clicked = false, apply_clicked = false;
    ImGui::PushID("##picker_cancel");
    cancel_clicked = hit_item(ImVec2(cancel_x, button_y), ImVec2(64.0f, 24.0f), true,
                              &cancel_hover);
    ImGui::PopID();
    ImGui::PushID("##picker_apply");
    apply_clicked = hit_item(ImVec2(apply_x, button_y), ImVec2(58.0f, 24.0f), true,
                             &apply_hover);
    ImGui::PopID();

    fill_round(cancel_x, button_y, cancel_x + 64.0f, button_y + 24.0f, 3.0f,
               cancel_hover ? rgba(Theme::RowHover) : rgba(Theme::Row));
    stroke_round(cancel_x, button_y, cancel_x + 64.0f, button_y + 24.0f, 3.0f,
                 rgba(Theme::Line), 1.0f);
    draw_text(ui_font(), small_px(), cancel_x, button_y, cancel_x + 64.0f,
              button_y + 24.0f, rgba(Theme::Text), "Cancelar", 1);

    fill_round(apply_x, button_y, apply_x + 58.0f, button_y + 24.0f, 3.0f,
               apply_hover ? accent_color(0.82f) : accent_color(1.0f));
    draw_text(ui_font(), small_px(), apply_x, button_y, apply_x + 58.0f,
              button_y + 24.0f, rgba(Theme::White), "Aplicar", 1);

    if (cancel_clicked) {
        g_click_consumed = true;
        play_click_sound();
        close_color_picker();
    } else if (apply_clicked) {
        g_click_consumed = true;
        play_click_sound();
        if (config && g_color.slot >= 0 && g_color.slot < BR_COLOR_COUNT) {
            for (int i = 0; i < 3; ++i)
                config->color[g_color.slot].rgb[i] = g_color.working[i];
        }
        close_color_picker();
    }
}

void draw_eac_warning(BR_Config* config) {
    if (!g_eac_open) return;
    ImDrawList* draw = g_frame.draw;
    const float ox = g_frame.origin.x;
    const float oy = g_frame.origin.y;
    draw->AddRectFilled(ImVec2(ox, oy), ImVec2(ox + kWidth, oy + kHeight),
                        rgba(0x000000, 0.72f), 10.0f);

    const float box_w = 420.0f;
    const float box_h = 252.0f;
    const float x = ox + (kWidth - box_w) * 0.5f;
    const float y = oy + (kHeight - box_h) * 0.5f;
    draw->AddRectFilled(ImVec2(x, y), ImVec2(x + box_w, y + box_h), rgba(0x0D0E12));
    draw->AddRect(ImVec2(x, y), ImVec2(x + box_w, y + box_h), rgba(Theme::Danger, 0.85f),
                  0.0f, 1.0f);

    draw_text(bold_font(), text_px(), x + 16.0f, y + 6.0f, x + box_w - 16.0f, y + 32.0f,
              rgba(Theme::Danger), "AVISO - EASY ANTI-CHEAT", 0);
    draw_divider(x + 14.0f, x + box_w - 14.0f, y + 36.0f);

    float ty = y + 46.0f;
    ty += draw_wrapped(ui_font(), small_px(), x + 16.0f, ty, x + box_w - 16.0f,
                       rgba(Theme::Text),
                       "O Easy Anti-Cheat detecta o aimbot quando ele é usado de forma descarada:") + 6.0f;
    static const char* const bullets[3] = {
        "travas instantâneas e giros impossíveis;",
        "headshot em alvo que você não estava vendo;",
        "sequência de kills sem erro nenhum."
    };
    for (int i = 0; i < 3; ++i) {
        draw->AddCircleFilled(ImVec2(x + 23.0f, ty + small_px() * 0.62f), 1.8f,
                              rgba(Theme::Danger), 10);
        ty += draw_wrapped(ui_font(), small_px(), x + 32.0f, ty, x + box_w - 16.0f,
                           rgba(Theme::SubText), bullets[i]) + 3.0f;
    }
    ty += 4.0f;
    draw_wrapped(ui_font(), tiny_px(), x + 16.0f, ty, x + box_w - 16.0f,
                 rgba(Theme::SubText),
                 "Não nos responsabilizamos por banimentos causados pelo aimbot. "
                 "O risco é seu: use com moderação e por sua conta.");

    const float button_y = y + box_h - 40.0f;
    const float cancel_w = 92.0f;
    const float apply_w = 140.0f;
    const float cancel_x = x + box_w - 16.0f - cancel_w;
    const float apply_x = cancel_x - 10.0f - apply_w;
    bool cancel_hover = false, apply_hover = false, cancel_clicked = false, apply_clicked = false;
    ImGui::PushID("##eac_cancel");
    cancel_clicked = hit_item(ImVec2(cancel_x, button_y), ImVec2(cancel_w, 28.0f), true,
                              &cancel_hover);
    ImGui::PopID();
    ImGui::PushID("##eac_apply");
    apply_clicked = hit_item(ImVec2(apply_x, button_y), ImVec2(apply_w, 28.0f), true,
                             &apply_hover);
    ImGui::PopID();

    fill_round(cancel_x, button_y, cancel_x + cancel_w, button_y + 28.0f, 4.0f,
               cancel_hover ? rgba(Theme::RowHover) : rgba(Theme::Row));
    stroke_round(cancel_x, button_y, cancel_x + cancel_w, button_y + 28.0f, 4.0f,
                 rgba(Theme::Line), 1.0f);
    draw_text(ui_font(), small_px(), cancel_x, button_y, cancel_x + cancel_w,
              button_y + 28.0f, rgba(Theme::Text), "Cancelar", 1);

    fill_round(apply_x, button_y, apply_x + apply_w, button_y + 28.0f, 4.0f,
               apply_hover ? accent_color(0.90f) : accent_color(0.78f));
    stroke_round(apply_x, button_y, apply_x + apply_w, button_y + 28.0f, 4.0f,
                 accent_color(1.0f), 1.0f);
    draw_text(ui_font(), small_px(), apply_x, button_y, apply_x + apply_w,
              button_y + 28.0f, rgba(Theme::White), "Entendi e ativar", 1);

    if (cancel_clicked) {
        g_click_consumed = true;
        play_click_sound();
        g_eac_open = false;
        if (config) config->aa_on = 0;
    } else if (apply_clicked) {
        g_click_consumed = true;
        play_click_sound();
        g_eac_open = false;
        if (config) config->aa_on = 1;
    }
}

void draw_outer_border() {
    stroke_round(g_frame.origin.x + 0.5f, g_frame.origin.y + 0.5f,
                 g_frame.origin.x + kWidth - 0.5f, g_frame.origin.y + kHeight - 0.5f,
                 8.5f, accent_color(0.28f), 1.0f);
}

}  // namespace

void br_ui_load_fonts(ImGuiIO& io, BR_MenuAssets& assets) {
    auto load = [&](const char* path, float size) -> ImFont* {
        if (!path) return nullptr;
        const DWORD attributes = GetFileAttributesA(path);
        if (attributes == INVALID_FILE_ATTRIBUTES ||
            (attributes & FILE_ATTRIBUTE_DIRECTORY))
            return nullptr;
        ImFontConfig config = {};
        config.Flags |= ImFontFlags_NoLoadError;
        config.OversampleH = 2;
        config.OversampleV = 1;
        config.RasterizerMultiply = 1.08f;
        return io.Fonts->AddFontFromFileTTF(path, size, &config);
    };

    assets.ui = load("C:\\Windows\\Fonts\\segoeui.ttf", 16.0f);
    assets.ui_bold = load("C:\\Windows\\Fonts\\segoeuib.ttf", 16.0f);
    if (!assets.ui_bold) assets.ui_bold = assets.ui;
    if (!assets.ui) assets.ui = io.Fonts->AddFontDefault();
    assets.title = assets.ui_bold;
    assets.small_font = assets.ui;
    assets.tiny_font = assets.ui;
    assets.icons = load("C:\\Windows\\Fonts\\segmdl2.ttf", 16.0f);
    if (!assets.icons) assets.icons = assets.ui;
    assets.icons_small = assets.icons;

    char executable[MAX_PATH] = {};
    if (GetModuleFileNameA(nullptr, executable, sizeof(executable))) {
        char* slash = strrchr(executable, '\\');
        if (slash) *(slash + 1) = 0;
    }
    static const char* const file_names[5] = {
        "TTNormsTrlCnd-Medium.otf",
        "C:\\Windows\\Fonts\\segoeui.ttf",
        "C:\\Windows\\Fonts\\arial.ttf",
        "C:\\Windows\\Fonts\\tahoma.ttf",
        "C:\\Windows\\Fonts\\consola.ttf"
    };
    for (int i = 0; i < 5; ++i) {
        char path[MAX_PATH * 2] = {};
        if (i == 0) snprintf(path, sizeof(path), "%s%s", executable, file_names[i]);
        else snprintf(path, sizeof(path), "%s", file_names[i]);
        assets.esp_preview_fonts[i] = load(path, 16.0f);
    }
}

void br_ui_set_account(const char* name, const char* plan, int days_remaining) {
    strncpy_s(g_account_name, sizeof(g_account_name), name ? name : "", _TRUNCATE);
    strncpy_s(g_account_plan, sizeof(g_account_plan), plan ? plan : "", _TRUNCATE);
    g_account_days = days_remaining;
}

void br_ui_set_page(int page) {
    if (page >= 0 && page < 5) {
        g_page = page;
        close_combo();
    }
}

void br_ui_reset_state() {
    g_page = 0;
    close_combo();
    g_color = ColorPickerState{};
    g_eac_open = false;
    g_click_consumed = false;
    g_combo_click_handled = false;
    g_escape_consumed = false;
    g_hover_item = 0;
    g_hover_seen = false;
    g_status_text[0] = 0;
    g_status_ok = true;
    g_status_until = 0;
}

bool br_ui_is_modal_active() {
    return modal_open();
}

bool br_ui_escape_consumed() {
    return g_escape_consumed;
}

void br_ui_render(BR_Config* config, const BR_MenuContext& context) {
    if (!config || !context.assets.ui) return;

    g_frame.config = config;
    g_frame.context = &context;
    g_frame.origin = ImVec2(context.origin_x, context.origin_y);
    // The menu chrome uses Brasa red; the 15-slot ESP palette remains entirely
    // owned by the config and is never overridden by the theme.
    g_frame.accent = IM_COL32(226, 30, 42, 255);
    int font_scale = config->menu_font_scale;
    if (font_scale < 75) font_scale = 75;
    if (font_scale > 150) font_scale = 150;
    g_frame.scale = (float)font_scale / 100.0f;

    g_click_consumed = false;
    g_combo_click_handled = false;
    g_escape_consumed = false;
    g_hover_seen = false;
    br_menu_sound_set_enabled(config->ui_sounds != 0);

    if (g_status_text[0] && GetTickCount64() > g_status_until) g_status_text[0] = 0;

    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        if (g_color.open) {
            close_color_picker();
            g_escape_consumed = true;
        } else if (g_eac_open) {
            g_eac_open = false;
            config->aa_on = 0;
            g_escape_consumed = true;
        } else if (g_combo.id) {
            close_combo();
            g_escape_consumed = true;
        }
    }

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 10.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg,
        ImVec4(10.0f / 255.0f, 8.0f / 255.0f, 10.0f / 255.0f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    ImGui::SetNextWindowPos(g_frame.origin, ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(kWidth, kHeight), ImGuiCond_Always);
    ImGui::Begin("##BrasaMenu", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                 ImGuiWindowFlags_NoSavedSettings |
                 ImGuiWindowFlags_NoBringToFrontOnFocus |
                 ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoScrollWithMouse);

    g_frame.origin = ImGui::GetWindowPos();
    g_frame.draw = ImGui::GetWindowDrawList();

    draw_connected_particles();
    draw_sidebar();

    switch (g_page) {
        case 0: page_aimbot(config); break;
        case 1: page_visual(config); break;
        case 2: page_world(config); break;
        case 3: page_colors(config); break;
        default: page_settings(config); break;
    }

    draw_combo_popup();
    if (g_combo.id && ImGui::IsMouseClicked(0) && !g_combo_click_handled)
        close_combo();

    draw_outer_border();
    if (g_eac_open) draw_eac_warning(config);
    if (g_color.open) draw_color_picker(config);

    // Forget the hovered control once the pointer leaves every item so coming
    // back to the same row plays the hover tick again.
    if (!g_hover_seen) g_hover_item = 0;

    ImGui::End();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(3);
}
