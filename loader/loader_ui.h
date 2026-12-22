// Brasa Cheats - RobRun loader UI (modern dark + crimson visual language).
// Mirrors the Brasa Spoofer loader look: 640x410 window, 62px sidebar with
// logo badge + account tile, connected particles background, two-column
// cards with crimson section labels, green status pills, gradient primary
// buttons and a centered auth layout for login / registration.
//
// Included by loader.cpp right after load_logo(); uses the loader globals
// declared above (state machine, account data, logs, prereq results) and
// replaces set_red_theme() / render_frame().
#pragma execution_character_set("utf-8")

namespace lr {

constexpr float W = 640.0f;
constexpr float H = 410.0f;
constexpr float Sidebar = 62.0f;
constexpr float LeftX = 84.0f;
constexpr float LeftRight = 336.0f;
constexpr float RightX = 362.0f;
constexpr float RightRight = 616.0f;
constexpr float AuthCX = 320.0f;                 // auth screens have no sidebar, so centre in the window
constexpr float AuthW = 300.0f;
constexpr float AuthX = AuthCX - AuthW * 0.5f;   // 201
constexpr float HeaderRight = W - 78.0f;         // account line stops before chrome buttons

namespace Theme {
constexpr unsigned int Window = 0x0A080A;
constexpr unsigned int Sidebar = 0x0C090B;
constexpr unsigned int Row = 0x110D0F;
constexpr unsigned int RowHover = 0x1A1114;
constexpr unsigned int Input = 0x110D0F;
constexpr unsigned int Line = 0x24171B;
constexpr unsigned int LineSoft = 0x160F12;
constexpr unsigned int Track = 0x2A1B1F;
constexpr unsigned int Text = 0xEFE9EA;
constexpr unsigned int SubText = 0xB4A4A8;
constexpr unsigned int Muted = 0x7E6A6F;
constexpr unsigned int White = 0xF6F2F3;
constexpr unsigned int Success = 0x55D98A;
constexpr unsigned int Danger = 0xE45A67;
constexpr unsigned int Warn = 0xF0B454;
constexpr unsigned int Info = 0x91A5D4;
constexpr unsigned int Accent = 0xE21E2A;
constexpr unsigned int AccentBright = 0xFF3A45;
constexpr unsigned int AccentSoft = 0xFF6B75;
constexpr unsigned int AccentDark = 0x35151B;
constexpr unsigned int Panel = 0x0E0A0C;
}  // namespace Theme

namespace Icons {
const char *const Contact  = "\xEE\x9D\xBB";  // E77B
const char *const Shield   = "\xEE\xA0\xBD";  // E83D
const char *const Keyboard = "\xEE\x9D\xA5";  // E765
const char *const Play     = "\xEE\x9D\xA8";  // E768
const char *const Check    = "\xEE\x9C\xBE";  // E73E
const char *const Refresh  = "\xEE\x9C\xAC";  // E72C
const char *const Warning  = "\xEE\x9E\xBA";  // E7BA
const char *const Error    = "\xEE\x9E\x83";  // E783
const char *const Info     = "\xEE\xA5\x86";  // E946
const char *const Minimize = "\xEE\xA4\xA1";  // E921
const char *const Close    = "\xEE\xA2\xBB";  // E8BB
const char *const Back     = "\xEE\x9C\xAB";  // E72B
}  // namespace Icons

static ImFont *g_lr_ui = nullptr;
static ImFont *g_lr_bold = nullptr;
static ImFont *g_lr_icons = nullptr;

struct Frame {
    ImDrawList *dl = nullptr;
    ImVec2 o = ImVec2(0.0f, 0.0f);
    float time = 0.0f;
    float fade = 1.0f;
    float scale = 1.0f;   // DPI scale: layout is authored at 640x410 logical px
};
static Frame g_lr;

static int g_lr_active_field = 0;
static int g_lr_page = 0;   // connected main area: 0 dashboard, 1 account, 2 requirements

// Logical length -> physical pixels.
static float S(float v) { return v * g_lr.scale; }
// Stroke width: rounded to whole physical pixels so 1px borders stay crisp.
static float SW(float v) {
    const float t = floorf(v * g_lr.scale + 0.5f);
    return t < 1.0f ? 1.0f : t;
}
// Font pixel size: snapped up to a whole physical pixel. ImGui rounds requested
// sizes to integers when choosing the baked atlas entry, so a fractional size
// (e.g. 11.5) gets resampled with bilinear filtering and looks blurry. Drawing
// at the rounded size keeps the glyphs at 1:1 with their atlas bitmap.
static float snap_px(float px) {
    const float v = px * g_lr.scale;
    const float i = ceilf(v - 0.001f);
    return i < 1.0f ? 1.0f : i;
}

static ImVec2 P(float x, float y) {
    return ImVec2(g_lr.o.x + x * g_lr.scale, g_lr.o.y + y * g_lr.scale);
}

static float clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static ImU32 rgba(unsigned int rgb, float alpha = 1.0f) {
    float a = clampf(alpha, 0.0f, 1.0f) * g_lr.fade;
    return IM_COL32((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF,
                    (int)(a * 255.0f + 0.5f));
}

// Multiplies the alpha of an existing colour (so state fade is preserved).
static ImU32 with_alpha(ImU32 color, float mul) {
    float a = (float)((color >> 24) & 0xFF) * clampf(mul, 0.0f, 1.0f);
    return (color & 0x00FFFFFFu) | ((ImU32)(a + 0.5f) << 24);
}

static ImU32 mixc(ImU32 a, ImU32 b, float t) {
    t = clampf(t, 0.0f, 1.0f);
    ImU32 r = (ImU32)(((a >> 0) & 0xFF) + (((b >> 0) & 0xFF) - ((a >> 0) & 0xFF)) * t);
    ImU32 g = (ImU32)(((a >> 8) & 0xFF) + (((b >> 8) & 0xFF) - ((a >> 8) & 0xFF)) * t);
    ImU32 bl = (ImU32)(((a >> 16) & 0xFF) + (((b >> 16) & 0xFF) - ((a >> 16) & 0xFF)) * t);
    ImU32 al = (ImU32)(((a >> 24) & 0xFF) + (((b >> 24) & 0xFF) - ((a >> 24) & 0xFF)) * t);
    return (al << 24) | (bl << 16) | (g << 8) | r;
}

static ImVec2 measure(ImFont *font, float px, const char *text) {
    if (!font || !text) return ImVec2(0.0f, 0.0f);
    const ImVec2 r = font->CalcTextSizeA(snap_px(px), FLT_MAX, 0.0f, text);
    return ImVec2(r.x / g_lr.scale, r.y / g_lr.scale);
}

static float wrapped_h(ImFont *font, float px, const char *text, float wrap_w) {
    if (!font || !text || !text[0] || wrap_w <= 0.0f) return 0.0f;
    const float sz = snap_px(px);
    return font->CalcTextSizeA(sz, FLT_MAX, S(wrap_w), text).y / g_lr.scale;
}

// align: 0 left, 1 centre, 2 right.
static void text(ImFont *font, float px, float left, float top, float right,
                 float bottom, ImU32 color, const char *s, int align = 0) {
    if (!font || !s || !s[0] || right <= left || bottom <= top) return;
    const ImVec2 ts = measure(font, px, s);
    float x = left;
    if (align == 1) x = left + (right - left - ts.x) * 0.5f;
    else if (align == 2) x = right - ts.x;
    const float y = top + (bottom - top - ts.y) * 0.5f;
    g_lr.dl->PushClipRect(P(left, top), P(right, bottom), true);
    g_lr.dl->AddText(font, snap_px(px), P(x, y), color, s);
    g_lr.dl->PopClipRect();
}

static void icon(const char *glyph, float left, float top, float right, float bottom,
                 ImU32 color, float px = 18.5f) {
    text(g_lr_icons ? g_lr_icons : g_lr_ui, px, left, top, right, bottom, color, glyph, 1);
}

static float wrapped(ImFont *font, float px, float left, float top, float right,
                     ImU32 color, const char *s) {
    if (!font || !s || !s[0] || right <= left) return 0.0f;
    const float sz = snap_px(px);
    const float wrap_w = S(right - left);
    const ImVec2 ts = font->CalcTextSizeA(sz, FLT_MAX, wrap_w, s);
    g_lr.dl->PushClipRect(P(left, top), P(right, top + ts.y / g_lr.scale + 2.0f), true);
    g_lr.dl->AddText(font, sz, P(left, top), color, s, nullptr, wrap_w);
    g_lr.dl->PopClipRect();
    return ts.y / g_lr.scale;
}

static bool mouse_in(float left, float top, float right, float bottom) {
    const ImVec2 m = ImGui::GetIO().MousePos;
    const float mx = (m.x - g_lr.o.x) / g_lr.scale;
    const float my = (m.y - g_lr.o.y) / g_lr.scale;
    return mx >= left && mx <= right && my >= top && my <= bottom;
}

static void fill(float left, float top, float right, float bottom, float radius, ImU32 color) {
    g_lr.dl->AddRectFilled(P(left, top), P(right, bottom), color, S(radius));
}

static void stroke(float left, float top, float right, float bottom, float radius,
                   ImU32 color, float thickness = 1.0f) {
    g_lr.dl->AddRect(P(left, top), P(right, bottom), color, S(radius), 0, SW(thickness));
}

static void panel(float left, float top, float right, float bottom) {
    fill(left, top, right, bottom, 10.0f, rgba(Theme::Panel, 0.88f));
    stroke(left, top, right, bottom, 10.0f, rgba(Theme::Line), 1.0f);
}

static void divider(float left, float right, float y) {
    const float yy = floorf(S(y) + 0.5f) / g_lr.scale;   // snap to a physical pixel row
    g_lr.dl->AddLine(P(left, yy), P(right, yy), rgba(Theme::LineSoft), SW(1.0f));
}

static void section(float x, float right, float y, const char *label) {
    text(g_lr_bold, 11.5f, x, y, right, y + 18.0f, rgba(Theme::Accent, 0.86f), label, 0);
}

static void fit_text(ImFont *font, float px, const char *src, float max_w,
                     char *out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    if (!src) src = "";
    if (max_w <= 0.0f || measure(font, px, src).x <= max_w) {
        strncpy_s(out, out_sz, src, _TRUNCATE);
        return;
    }
    const float ell_w = measure(font, px, "...").x;
    size_t len = strlen(src);
    if (len > 250) len = 250;
    while (len > 0) {
        while (len > 0 && ((unsigned char)src[len] & 0xC0) == 0x80) --len;
        char tmp[256];
        memcpy(tmp, src, len);
        tmp[len] = 0;
        if (measure(font, px, tmp).x + ell_w <= max_w) {
            snprintf(out, out_sz, "%s...", tmp);
            return;
        }
        if (len == 0) break;
        --len;
    }
    strncpy_s(out, out_sz, src, _TRUNCATE);
}

static const char *dots() {
    static const char *d[] = { "", ".", "..", "..." };
    return d[(int)((GetTickCount64() / 400ULL) % 4ULL)];
}

static void glow(float cx, float cy, float rx, float ry, unsigned int rgb, float alpha) {
    const int layers = 14;
    for (int i = 0; i < layers; ++i) {
        const float s = 1.0f - (float)i / (float)layers;
        const float a = alpha * (1.7f / (float)layers) * (0.35f + 0.65f * s);
        g_lr.dl->AddEllipseFilled(P(cx, cy), ImVec2(S(rx * s), S(ry * s)), rgba(rgb, a), 0.0f, 48);
    }
}

struct Hit {
    bool clicked = false;
    bool hovered = false;
    bool held = false;
};

static Hit hit_region(const void *key, float left, float top, float right, float bottom,
                      bool enabled) {
    Hit out;
    if (!enabled) {
        out.hovered = mouse_in(left, top, right, bottom);
        return out;
    }
    ImGui::SetCursorScreenPos(P(left, top));
    ImGui::PushID(key);
    out.clicked = ImGui::InvisibleButton("##hit", ImVec2(S(right - left), S(bottom - top)));
    out.hovered = ImGui::IsItemHovered();
    out.held = ImGui::IsItemActive();
    ImGui::PopID();
    return out;
}

static float hover_anim(const void *key, bool hovered, float speed = 15.0f) {
    struct Entry { const void *key; float value; };
    static Entry entries[32] = {};
    static int count = 0;
    float dt = ImGui::GetIO().DeltaTime;
    if (dt < 0.0f) dt = 0.0f;
    if (dt > 0.1f) dt = 0.1f;
    for (int i = 0; i < count; ++i) {
        if (entries[i].key == key) {
            float &v = entries[i].value;
            const float target = hovered ? 1.0f : 0.0f;
            v += (target - v) * (1.0f - expf(-speed * dt));
            if (v < 0.001f) v = 0.0f;
            if (v > 0.999f && hovered) v = 1.0f;
            return v;
        }
    }
    if (count < 32) {
        entries[count].key = key;
        entries[count].value = 0.0f;
        ++count;
    }
    return hovered ? 0.0f : 0.0f;
}

// ---------------------------------------------------------------------------
// Visual components
// ---------------------------------------------------------------------------
static void logo_badge(float cx, float cy, float radius, float pulse) {
    const float halo = radius + 3.0f + pulse * 1.2f;
    g_lr.dl->AddCircleFilled(P(cx, cy), S(halo), rgba(Theme::Accent, 0.12f + pulse * 0.04f), 48);
    g_lr.dl->AddCircleFilled(P(cx, cy), S(radius), rgba(Theme::Row), 48);
    g_lr.dl->AddCircleFilled(P(cx, cy), S(radius - 1.5f), rgba(0x1A0E12), 48);
    if (g_logo_srv && g_logo_w && g_logo_h) {
        const float inner = radius - 2.0f;
        const float art = 0.625f * (float)(g_logo_w < g_logo_h ? g_logo_w : g_logo_h);
        const float scale = inner / art;
        const float w = (float)g_logo_w * scale;
        const float h = (float)g_logo_h * scale;
        g_lr.dl->AddImage((ImTextureID)(intptr_t)g_logo_srv,
                          P(cx - w * 0.5f, cy - h * 0.5f),
                          P(cx + w * 0.5f, cy + h * 0.5f),
                          ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), rgba(0xFFFFFF));
    } else {
        text(g_lr_bold, 19.0f, cx - radius, cy - radius, cx + radius, cy + radius,
             rgba(Theme::White), "B", 1);
    }
    g_lr.dl->AddCircle(P(cx, cy), S(radius), rgba(Theme::Accent, 0.92f), 48, SW(1.6f));
}

static void avatar_round(float cx, float cy, float radius, float ring_alpha,
                         float ring_w, float glow_alpha) {
    if (glow_alpha > 0.01f)
        g_lr.dl->AddCircleFilled(P(cx, cy), S(radius + 3.5f),
                                 rgba(Theme::Accent, 0.22f * glow_alpha), 48);
    g_lr.dl->AddCircleFilled(P(cx, cy), S(radius), rgba(Theme::Row), 48);
    const float inner = radius - 2.2f;
    if (inner > 1.0f) {
        if (g_avatar_srv && g_avatar_w && g_avatar_h) {
            g_lr.dl->AddImageRounded((ImTextureID)(intptr_t)g_avatar_srv,
                P(cx - inner, cy - inner), P(cx + inner, cy + inner),
                ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f), rgba(0xFFFFFF), S(inner));
        } else {
            g_lr.dl->AddCircleFilled(P(cx, cy), S(inner),
                                     rgba(0x2A1218), 48);
            char init[2] = { 'B', 0 };
            if (g_username[0]) {
                init[0] = g_username[0];
                if (init[0] >= 'a' && init[0] <= 'z') init[0] = (char)(init[0] - 32);
            }
            text(g_lr_bold, inner * 0.95f, cx - radius, cy - radius, cx + radius,
                 cy + radius, rgba(Theme::White), init, 1);
        }
    }
    if (ring_w > 0.0f)
        g_lr.dl->AddCircle(P(cx, cy), S(radius), rgba(Theme::Accent, ring_alpha), 48, SW(ring_w));
}

static void icon_tile(float x, float y, float size, ImU32 color, const char *glyph) {
    fill(x, y, x + size, y + size, size * 0.34f, with_alpha(color, 0.12f));
    stroke(x, y, x + size, y + size, size * 0.34f, with_alpha(color, 0.32f), 1.0f);
    icon(glyph, x, y, x + size, y + size, color, size > 26.0f ? 18.0f : 15.0f);
}

static float chip(float right, float y, const char *label, ImU32 color) {
    if (!label || !label[0]) return 0.0f;
    const float w = measure(g_lr_bold, 10.0f, label).x + 16.0f;
    const float l = right - w;
    fill(l, y, right, y + 18.0f, 9.0f, with_alpha(color, 0.12f));
    stroke(l, y, right, y + 18.0f, 9.0f, with_alpha(color, 0.42f), 1.0f);
    text(g_lr_bold, 10.0f, l, y, right, y + 18.0f, color, label, 1);
    return w;
}

static void wrapped_centered(ImFont *font, float px, float left, float top, float width,
                             float height, ImU32 color, const char *s) {
    if (!font || !s || !s[0] || width <= 0.0f || height <= 0.0f) return;
    const ImVec2 ts = font->CalcTextSizeA(snap_px(px), FLT_MAX, S(width), s);
    float ty = top + (height - ts.y / g_lr.scale) * 0.5f;
    if (ty < top) ty = top;
    wrapped(font, px, left, ty, left + width, color, s);
}

static void status_panel(float x, float y, float w, float h, ImU32 color,
                         const char *glyph, const char *title, const char *sub,
                         const char *chip_label) {
    panel(x, y, x + w, y + h);
    icon_tile(x + 12.0f, y + 12.0f, 27.0f, color, glyph);
    float text_right = x + w - 10.0f;
    if (chip_label && chip_label[0]) {
        const float cw = measure(g_lr_bold, 10.0f, chip_label).x + 16.0f;
        chip(x + w - 12.0f, y + h * 0.5f - 9.0f, chip_label, color);
        text_right = x + w - cw - 22.0f;
    }
    char tb[96];
    fit_text(g_lr_bold, 11.5f, title, text_right - (x + 48.0f), tb, sizeof(tb));
    text(g_lr_bold, 11.5f, x + 48.0f, y + 10.0f, text_right, y + 30.0f, rgba(Theme::White), tb, 0);
    wrapped_centered(g_lr_ui, 10.0f, x + 48.0f, y + 30.0f, text_right - (x + 48.0f),
                     h - 38.0f, rgba(Theme::SubText), sub);
}

static const char *friendly_plan_label(const char *plan) {
    if (!plan || !plan[0]) return "";
    if (!_stricmp(plan, "permanent")) return "Plano permanente";
    if (!_stricmp(plan, "admin"))     return "Plano administrador";
    if (!_stricmp(plan, "standard"))  return "Plano padrão";
    if (!_stricmp(plan, "30d"))       return "Plano de 30 dias";
    if (!_stricmp(plan, "15d"))       return "Plano de 15 dias";
    if (!_stricmp(plan, "7d"))        return "Plano de 7 dias";
    if (!_stricmp(plan, "3d"))        return "Plano de 3 dias";
    if (!_stricmp(plan, "1d"))        return "Plano de 1 dia";
    // Custom plan codes created in the admin panel (for example "45d" or "60d-2").
    {
        char *end = nullptr;
        long n = strtol(plan, &end, 10);
        if (n > 0 && end && (*end == 'd' || *end == 'D')) {
            if (n == 1) return "Plano de 1 dia";
            static char buf[64];
            snprintf(buf, sizeof(buf), "Plano de %ld dias", n);
            return buf;
        }
    }
    return plan;
}

static void account_line(char *buf, size_t n) {
    if (g_username[0]) {
        const char *pl = friendly_plan_label(g_plan);
        if (pl && pl[0]) snprintf(buf, n, "%s · %s", g_username, pl);
        else             snprintf(buf, n, "%s", g_username);
    } else {
        snprintf(buf, n, "Brasa Cheats · RobRun");
    }
}

static void account_panel(float x, float y, float w, float h) {
    panel(x, y, x + w, y + h);
    icon_tile(x + 10.0f, y + (h - 24.0f) * 0.5f, 24.0f, rgba(Theme::Success), Icons::Contact);
    char days[24];
    if (g_days >= 36000) strcpy_s(days, "Vitalício");
    else if (g_days == 1) strcpy_s(days, "1 dia");
    else if (g_days > 1) snprintf(days, sizeof(days), "%d dias", g_days);
    else strcpy_s(days, "Ativo");
    const float cw = measure(g_lr_bold, 10.0f, days).x + 16.0f;
    chip(x + w - 10.0f, y + h * 0.5f - 9.0f, days, rgba(Theme::Success));
    const float text_w = (x + w - 10.0f - cw - 8.0f) - (x + 42.0f);
    char title[80];
    fit_text(g_lr_bold, 11.5f, g_username[0] ? g_username : "Conta", text_w, title, sizeof(title));
    text(g_lr_bold, 11.5f, x + 42.0f, y + 8.0f, x + 42.0f + text_w, y + 28.0f, rgba(Theme::White), title, 0);
    char sub[96];
    const char *pl = friendly_plan_label(g_plan);
    fit_text(g_lr_ui, 10.0f, (pl && pl[0]) ? pl : "Acesso vinculado", text_w, sub, sizeof(sub));
    text(g_lr_ui, 10.0f, x + 42.0f, y + 28.0f, x + 42.0f + text_w, y + 48.0f, rgba(Theme::SubText), sub, 0);
}

static void tip_panel(float x, float y, float w, float h, ImU32 color,
                      const char *glyph, const char *body) {
    panel(x, y, x + w, y + h);
    icon_tile(x + 10.0f, y + (h - 24.0f) * 0.5f, 24.0f, color, glyph);
    wrapped_centered(g_lr_ui, 10.0f, x + 42.0f, y + 8.0f, w - 54.0f, h - 16.0f,
                     rgba(Theme::SubText), body);
}

static void steps_panel(float x, float y, float right, float bottom,
                        const char *const *titles, const char *const *descs, int count) {
    panel(x, y, right, bottom);
    const float row_h = (bottom - y - 12.0f) / (float)count;
    for (int i = 0; i < count; ++i) {
        const float ry = y + 8.0f + (float)i * row_h;
        const float cx = x + 24.0f;
        const float cy = ry + 11.0f;
        g_lr.dl->AddCircleFilled(P(cx, cy), S(10.0f), rgba(Theme::Accent, 0.14f), 32);
        g_lr.dl->AddCircle(P(cx, cy), S(10.0f), rgba(Theme::Accent, 0.50f), 32, SW(1.0f));
        char num[4];
        snprintf(num, sizeof(num), "%d", i + 1);
        text(g_lr_bold, 10.0f, cx - 10.0f, cy - 10.0f, cx + 10.0f, cy + 10.0f,
             rgba(Theme::AccentSoft), num, 1);
        text(g_lr_bold, 11.5f, x + 44.0f, ry, right - 12.0f, ry + 20.0f,
             rgba(Theme::White), titles[i], 0);
        wrapped(g_lr_ui, 10.0f, x + 44.0f, ry + 20.0f, right - 10.0f,
                rgba(Theme::SubText), descs[i]);
    }
}

static void log_panel(float x, float y, float w, float h, const char *title,
                      const char *sub, const std::vector<std::string> &lines) {
    panel(x, y, x + w, y + h);
    icon_tile(x + 10.0f, y + 8.0f, 22.0f, rgba(Theme::AccentSoft), Icons::Refresh);
    text(g_lr_bold, 11.5f, x + 38.0f, y + 6.0f, x + w - 10.0f, y + 24.0f,
         rgba(Theme::White), title, 0);
    text(g_lr_ui, 10.0f, x + 38.0f, y + 23.0f, x + w - 10.0f, y + 37.0f,
         rgba(Theme::Muted), sub, 0);
    divider(x + 12.0f, x + w - 12.0f, y + 42.0f);
    const float line_h = 15.0f;
    const float top = y + 48.0f;
    const float bottom = y + h - 8.0f;
    int max_lines = (int)((bottom - top) / line_h);
    if (max_lines < 1) max_lines = 1;
    const int total = (int)lines.size();
    const int start = total > max_lines ? total - max_lines : 0;
    g_lr.dl->PushClipRect(P(x + 8.0f, top - 2.0f), P(x + w - 8.0f, bottom + 2.0f), true);
    float ly = top;
    for (int i = start; i < total && ly + line_h <= bottom + 1.0f; ++i, ly += line_h) {
        g_lr.dl->AddCircleFilled(P(x + 18.0f, ly + line_h * 0.5f), S(2.0f),
                                 rgba(Theme::Accent, 0.85f), 8);
        char line[200];
        fit_text(g_lr_ui, 10.0f, lines[i].c_str(), w - 42.0f, line, sizeof(line));
        text(g_lr_ui, 10.0f, x + 26.0f, ly, x + w - 10.0f, ly + line_h,
             rgba(Theme::SubText), line, 0);
    }
    g_lr.dl->PopClipRect();
}

static void progress_moving(float x, float y, float w) {
    fill(x, y, x + w, y + 6.0f, 3.0f, rgba(Theme::Track));
    const float span = w * 0.34f;
    float t = fmodf(g_lr.time * 0.55f, 1.0f);
    if (t < 0.0f) t += 1.0f;
    const float px = x + t * (w - span);
    fill(px, y, px + span, y + 6.0f, 3.0f, rgba(Theme::Accent));
}

static bool button(const void *key, float left, float top, float right, float bottom,
                   const char *label, const char *glyph, int style, bool enabled,
                   bool pulse) {
    Hit h = hit_region(key, left, top, right, bottom, enabled);
    const float hv = hover_anim(key, h.hovered && enabled);
    const float hgt = bottom - top;
    const float dy = top + (h.held && enabled ? 0.5f : 0.0f);
    const float pulse_v = 0.5f + 0.5f * sinf(g_lr.time * 2.5f);
    ImU32 fg;
    if (!enabled) {
        fill(left, dy, right, dy + hgt, 10.0f, rgba(Theme::Row, 0.92f));
        stroke(left, dy, right, dy + hgt, 10.0f, rgba(Theme::Line), 1.0f);
        fg = rgba(Theme::Muted);
    } else if (style == 0) {
        const float glow_a = (0.05f + 0.08f * hv) * (0.4f + 0.6f * pulse_v);
        if (pulse || hv > 0.01f)
            glow(left + (right - left) * 0.5f, dy + hgt * 0.5f,
                 (right - left) * 0.55f, hgt * 1.6f, Theme::Accent, glow_a);
        ImU32 base = mixc(rgba(Theme::Accent), rgba(Theme::White),
                          0.04f + 0.12f * hv + (pulse ? 0.04f * pulse_v : 0.0f));
        fill(left, dy, right, dy + hgt, 10.0f, base);
        stroke(left, dy, right, dy + hgt, 10.0f,
               mixc(rgba(Theme::Accent), rgba(Theme::AccentBright), 0.30f + 0.60f * hv), 1.0f);
        g_lr.dl->AddLine(P(left + 10.0f, dy + 1.2f), P(right - 10.0f, dy + 1.2f),
                         rgba(0xFFFFFF, 0.10f + 0.10f * hv), SW(1.0f));
        fg = rgba(Theme::White);
    } else if (style == 1) {
        ImU32 bg = h.held ? rgba(0x45181E)
                          : (hv > 0.01f ? mixc(rgba(0x241116), rgba(0x35151B), hv)
                                        : rgba(0x241116));
        fill(left, dy, right, dy + hgt, 10.0f, bg);
        stroke(left, dy, right, dy + hgt, 10.0f,
               rgba(Theme::Danger, 0.55f + 0.40f * hv), 1.0f);
        fg = mixc(rgba(Theme::Danger), rgba(Theme::White), hv);
    } else {
        fill(left, dy, right, dy + hgt, 10.0f, mixc(rgba(Theme::Row), rgba(Theme::RowHover), hv));
        stroke(left, dy, right, dy + hgt, 10.0f,
               rgba(Theme::Accent, 0.48f + 0.47f * hv), 1.0f);
        fg = mixc(rgba(Theme::Text), rgba(Theme::White), hv);
    }
    if (glyph && glyph[0]) {
        ImU32 ic = !enabled ? rgba(Theme::Muted)
                            : (style == 0 ? rgba(Theme::White)
                                          : (style == 1 ? fg : rgba(Theme::Accent, 0.95f)));
        icon(glyph, left + 10.0f, dy, left + 36.0f, dy + hgt, ic, 16.5f);
        text(g_lr_bold, 11.5f, left + 38.0f, dy, right - 10.0f, dy + hgt, fg, label, 1);
    } else {
        text(g_lr_bold, 11.5f, left, dy, right, dy + hgt, fg, label, 1);
    }
    return h.clicked && enabled;
}

static bool input_field(int field_id, const char *label, const char *hint,
                        float x, float y, float w, float h, char *buf, size_t bufsz,
                        bool password) {
    const bool hovered = mouse_in(x, y, x + w, y + h);
    const bool focused = (g_lr_active_field == field_id);
    g_lr.dl->AddRectFilled(P(x, y), P(x + w, y + h), rgba(Theme::Input), S(8.0f));
    g_lr.dl->AddRect(P(x, y), P(x + w, y + h),
                     focused ? rgba(Theme::Accent, 0.88f)
                             : (hovered ? rgba(Theme::Accent, 0.42f) : rgba(Theme::Line)),
                     S(8.0f), 0, focused ? SW(1.5f) : SW(1.0f));

    ImFont *font = g_lr_ui ? g_lr_ui : ImGui::GetFont();
    const float px = 13.0f;
    const float text_h = font->CalcTextSizeA(snap_px(px), FLT_MAX, 0.0f, "Ag").y / g_lr.scale;
    float pady = (h - text_h) * 0.5f;
    if (pady < 0.0f) pady = 0.0f;

    ImGui::SetCursorScreenPos(P(x, y));
    ImGui::SetNextItemWidth(S(w));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(11.0f), S(pady)));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, S(8.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(239 / 255.0f, 233 / 255.0f, 234 / 255.0f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, ImVec4(126 / 255.0f, 106 / 255.0f, 111 / 255.0f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_TextSelectedBg, ImVec4(226 / 255.0f, 30 / 255.0f, 42 / 255.0f, 0.35f));
    ImGui::PushStyleColor(ImGuiCol_InputTextCursor, ImVec4(0.98f, 0.98f, 0.98f, 1.0f));
    ImGui::PushFont(font, snap_px(px));
    ImGuiInputTextFlags fl = ImGuiInputTextFlags_EnterReturnsTrue;
    if (password) fl |= ImGuiInputTextFlags_Password;
    const bool enter = ImGui::InputTextWithHint(label, hint, buf, bufsz, fl);
    const bool active = ImGui::IsItemActive();
    ImGui::PopFont();
    ImGui::PopStyleColor(7);
    ImGui::PopStyleVar(3);
    if (active) g_lr_active_field = field_id;
    else if (g_lr_active_field == field_id) g_lr_active_field = 0;
    return enter;
}

static void particles() {
    constexpr int count = 26;
    constexpr float connection = 92.0f;
    const float left = Sidebar + 9.0f;
    const float usable_w = (W - left - 10.0f) > 1.0f ? (W - left - 10.0f) : 1.0f;
    const float usable_h = (H - 20.0f) > 1.0f ? (H - 20.0f) : 1.0f;
    const float t = g_lr.time;
    ImVec2 pts[count];
    for (int i = 0; i < count; ++i) {
        const float seed = (float)i;
        const float bx = fmodf(seed * 87.13f + 19.0f, usable_w);
        const float by = fmodf(seed * 53.71f + 31.0f, usable_h);
        const float dx = t * (2.2f + fmodf(seed * 1.91f, 4.8f));
        const float dy = t * (1.2f + fmodf(seed * 1.37f, 3.2f));
        float px = fmodf(bx + dx + sinf(t * 0.43f + seed) * 10.0f + usable_w, usable_w);
        float py = fmodf(by + dy + cosf(t * 0.37f + seed * 0.7f) * 8.0f + usable_h, usable_h);
        pts[i] = P(left + px, 10.0f + py);
    }
    for (int a = 0; a < count; ++a) {
        for (int b = a + 1; b < count; ++b) {
            const float dx = pts[a].x - pts[b].x;
            const float dy = pts[a].y - pts[b].y;
            const float dist = sqrtf(dx * dx + dy * dy);
            const float conn = S(connection);
            if (dist < conn) {
                const float alpha = 0.13f * (1.0f - dist / conn);
                g_lr.dl->AddLine(pts[a], pts[b], rgba(Theme::White, alpha), SW(0.8f));
            }
        }
    }
    for (int i = 0; i < count; ++i)
        g_lr.dl->AddCircleFilled(pts[i], S(1.25f), rgba(Theme::White, 0.48f), 8);
}

// ---------------------------------------------------------------------------
// Chrome: sidebar, header, window buttons
// ---------------------------------------------------------------------------
static bool all_prereqs_ok() {
    const PrereqResult &p = g_prereq;
    return g_windows_compatible && p.vcrt && p.defender && p.game_closed;
}

static void ensure_prereqs() {
    if (!g_prereq.last_ms || now_ms() - g_prereq.last_ms > 1500) refresh_prereqs();
}

static int current_step() {
    switch (g_state) {
    case S_CONNECTED:
        return g_lr_page == 1 ? 0 : (g_lr_page == 2 ? 1 : 3);
    case S_KEYBIND: return 2;
    case S_LAUNCH_STATUS: case S_INIT: case S_LOAD_DRIVER: case S_POLICY_FIX:
    case S_WAIT_GAME: case S_LAUNCHING: case S_RUNNING: case S_GAME_RUNNING: return 3;
    default: return -1;
    }
}

static bool sidebar_nav_allowed() {
    return g_username[0] != 0 && (g_state == S_CONNECTED || g_state == S_KEYBIND);
}

static bool chrome_locked() {
    return g_state == S_LOAD_DRIVER || g_state == S_LAUNCHING ||
           g_state == S_RUNNING || g_state == S_POLICY_FIX;
}

static bool auth_layout() {
    return g_state == S_STARTUP_CHECK || g_state == S_UPDATING ||
           g_state == S_LOGIN || g_state == S_REGISTER || g_state == S_VALIDATING;
}

static void draw_sidebar() {
    g_lr.dl->AddRectFilled(P(0.0f, 0.0f), P(Sidebar, H), rgba(Theme::Sidebar), S(10.0f),
                           ImDrawFlags_RoundTopLeft | ImDrawFlags_RoundBottomLeft);
    g_lr.dl->AddLine(P(Sidebar - 0.5f, 0.0f), P(Sidebar - 0.5f, H),
                     rgba(Theme::LineSoft), SW(1.0f));

    const float pulse = 0.5f + 0.5f * sinf(g_lr.time * 2.1f);
    logo_badge(31.0f, 35.0f, 22.0f, pulse);

    static const char *const labels[4] = { "Conta", "Requisitos", "Tecla", "Iniciar" };
    static const char *const glyphs[4] = { Icons::Contact, Icons::Shield, Icons::Keyboard, Icons::Play };
    const int cur = current_step();
    const bool nav = sidebar_nav_allowed();
    static const char kTileKeys[4] = {};
    for (int i = 0; i < 4; ++i) {
        const float top = 66.0f + (float)i * 50.0f;
        const float left = 9.0f, right = 53.0f, bottom = top + 38.0f;
        const bool selected = (i == cur);
        const bool enabled = nav;
        const bool past = (cur >= 0 && i < cur);
        Hit hit = hit_region(&kTileKeys[i], 5.0f, top - 4.0f, 57.0f, top + 49.0f, enabled);
        const float hv = hover_anim(&kTileKeys[i], hit.hovered && enabled, 16.0f);
        if (hv > 0.01f && enabled) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            fill(left, top, right, bottom, 10.0f, rgba(Theme::RowHover, 0.90f * hv));
        }
        if (selected) {
            fill(left, top, right, bottom, 10.0f, rgba(Theme::Accent, 0.10f));
            fill(7.0f, top + 11.0f, 9.5f, top + 27.0f, 1.25f, rgba(Theme::Accent, 0.95f));
        }
        ImU32 icol;
        if (selected) icol = rgba(Theme::Text);
        else if (!enabled) icol = rgba(Theme::SubText, 0.40f);
        else {
            const ImU32 base = rgba(Theme::SubText, past ? 0.95f : 0.78f);
            icol = hv > 0.01f ? mixc(base, rgba(Theme::White), hv) : base;
        }
        icon(glyphs[i], left, top, right, bottom, icol, 19.0f);
        ImU32 lcol;
        if (selected) lcol = rgba(Theme::Accent, 0.95f);
        else if (!enabled) lcol = rgba(Theme::Muted, 0.55f);
        else {
            const ImU32 base = rgba(Theme::SubText, past ? 0.82f : 0.70f);
            lcol = hv > 0.01f ? mixc(base, rgba(Theme::AccentSoft), hv) : base;
        }
        text(g_lr_ui, 7.4f, 3.0f, top + 39.0f, 59.0f, top + 49.0f, lcol, labels[i], 1);
        if (hit.clicked && enabled) {
            if (i == 0) {
                if (g_state != S_CONNECTED) set_state(S_CONNECTED);
                g_lr_page = 1;
            } else if (i == 1) {
                if (g_state != S_CONNECTED) set_state(S_CONNECTED);
                g_lr_page = 2;
            } else if (i == 2) {
                set_state(S_KEYBIND);
            } else {
                if (g_state == S_KEYBIND) {
                    save_menu_key(g_menu_vk);
                    begin_launch_status_check();
                } else {
                    ensure_prereqs();
                    if (all_prereqs_ok()) set_state(S_KEYBIND);
                    else g_lr_page = 2;
                }
            }
        }
    }

    // Account tile at the bottom of the sidebar.
    const float tile_cx = 31.0f, tile_cy = 356.0f, tile_r = 21.0f;
    static const char kAcctKey = 0;
    Hit acct_hit = hit_region(&kAcctKey, tile_cx - 26.0f, tile_cy - 26.0f,
                              tile_cx + 26.0f, tile_cy + 26.0f, nav);
    const float acct_hv = hover_anim(&kAcctKey, acct_hit.hovered && nav, 16.0f);
    if (acct_hv > 0.01f && nav) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        g_lr.dl->AddCircleFilled(P(tile_cx, tile_cy), S(tile_r + 4.5f),
                                 rgba(Theme::Accent, 0.10f + 0.14f * acct_hv), 48);
    }
    if (acct_hit.clicked && nav) {
        if (g_state != S_CONNECTED) set_state(S_CONNECTED);
        g_lr_page = 1;
    }
    if (g_username[0]) {
        avatar_round(tile_cx, tile_cy, tile_r, 0.85f, 1.5f, 0.0f);
    } else {
        g_lr.dl->AddCircleFilled(P(tile_cx, tile_cy), S(tile_r + 3.5f), rgba(Theme::Accent, 0.14f), 48);
        g_lr.dl->AddCircleFilled(P(tile_cx, tile_cy), S(tile_r), rgba(Theme::Row), 48);
        if (g_logo_srv && g_logo_w && g_logo_h) {
            const float max_w = 29.0f, max_h = 29.0f;
            const float aspect = (float)g_logo_w / (float)g_logo_h;
            float w = max_w, h = w / aspect;
            if (h > max_h) { h = max_h; w = h * aspect; }
            g_lr.dl->AddImageRounded((ImTextureID)(intptr_t)g_logo_srv,
                P(tile_cx - w * 0.5f, tile_cy - h * 0.5f),
                P(tile_cx + w * 0.5f, tile_cy + h * 0.5f),
                ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f),
                rgba(0xFFFFFF), S(8.0f));
        } else {
            text(g_lr_bold, 17.0f, tile_cx - tile_r, tile_cy - tile_r,
                 tile_cx + tile_r, tile_cy + tile_r, rgba(Theme::White), "B", 1);
        }
        g_lr.dl->AddCircle(P(tile_cx, tile_cy), S(tile_r), rgba(Theme::Accent, 0.85f), 48, SW(1.5f));
    }
    char caption[24] = {};
    if (g_username[0]) {
        strncpy_s(caption, sizeof(caption), g_username, _TRUNCATE);
        if (strlen(g_username) > 9) {
            caption[8] = '.'; caption[9] = '.'; caption[10] = 0;
        }
    } else {
        strcpy_s(caption, "BRASA");
    }
    text(g_lr_ui, 7.4f, 4.0f, 381.0f, 58.0f, 393.0f, rgba(Theme::Accent, 0.90f), caption, 1);
}

static void draw_header(const char *title, const char *subtitle) {
    fill(72.0f, 25.0f, 76.0f, 44.0f, 2.0f, rgba(Theme::Accent, 0.95f));
    text(g_lr_bold, 15.5f, 84.0f, 20.0f, 356.0f, 48.0f, rgba(Theme::Text), title, 0);
    const float tw = measure(g_lr_bold, 15.5f, title).x;
    const float sx = 84.0f + tw + 12.0f;
    if (subtitle && subtitle[0] && sx < 344.0f && subtitle)
        text(g_lr_ui, 11.5f, sx, 21.0f, 552.0f, 47.0f, rgba(Theme::SubText), subtitle, 0);
    char line[160];
    account_line(line, sizeof(line));
    char fitted[160];
    fit_text(g_lr_bold, 10.0f, line, 208.0f, fitted, sizeof(fitted));
    const ImU32 col = g_username[0] ? rgba(Theme::AccentSoft, 0.88f) : rgba(Theme::Text, 0.45f);
    text(g_lr_bold, 10.0f, 354.0f, 20.0f, HeaderRight, 48.0f, col, fitted, 2);
    divider(LeftX, LeftRight, 61.0f);
    divider(RightX, RightRight, 61.0f);
}

static void draw_chrome() {
    static const char kKey = 0;       // stable addresses for InvisibleButton IDs
    static const char kKey2 = 0;
    const bool locked = chrome_locked();
    const bool enabled = !locked;
    const float by = 8.0f, bs = 26.0f;
    const float min_x = W - 58.0f, close_x = W - 30.0f;

    Hit hmin = hit_region(&kKey, min_x, by, min_x + bs, by + bs, enabled);
    Hit hclose = hit_region(&kKey2, close_x, by, close_x + bs, by + bs, enabled);
    const float hmin_v = hover_anim(&kKey, hmin.hovered && enabled);
    const float hclose_v = hover_anim(&kKey2, hclose.hovered && enabled);

    if (hmin_v > 0.01f)
        fill(min_x, by, min_x + bs, by + bs, 8.0f,
             mixc(rgba(Theme::Window), rgba(Theme::RowHover), hmin_v));
    ImU32 min_col = mixc(rgba(Theme::Muted), rgba(Theme::Text), hmin_v);
    if (!enabled) min_col = mixc(min_col, rgba(Theme::Window), 0.55f);
    icon(Icons::Minimize, min_x, by, min_x + bs, by + bs, min_col, 14.0f);

    if (hclose_v > 0.01f)
        fill(close_x, by, close_x + bs, by + bs, 8.0f,
             mixc(rgba(Theme::Window), rgba(0x5A171D), hclose_v));
    ImU32 close_col = mixc(rgba(Theme::Muted), rgba(Theme::Danger), hclose_v);
    if (!enabled) close_col = mixc(close_col, rgba(Theme::Window), 0.55f);
    icon(Icons::Close, close_x, by, close_x + bs, by + bs, close_col, 14.0f);

    if (hmin.clicked && enabled) ShowWindow(g_hwnd, SW_MINIMIZE);
    if (hclose.clicked && enabled) PostQuitMessage(0);
}

// ---------------------------------------------------------------------------
// Auth layout (centred column, same language as the Spoofer AuthForm)
// ---------------------------------------------------------------------------
static void auth_header(const char *title, const char *subtitle, float badge_cy,
                        float badge_r, float title_y, float sub_y, float divider_y) {
    const float pulse = 0.5f + 0.5f * sinf(g_lr.time * 2.1f);
    logo_badge(AuthCX, badge_cy, badge_r, pulse);
    const ImU32 title_col = mixc(rgba(Theme::Accent), rgba(Theme::AccentBright), 0.35f);
    text(g_lr_bold, 19.0f, 70.0f, title_y, W - 70.0f, title_y + 24.0f, title_col, title, 1);
    text(g_lr_ui, 11.5f, 70.0f, sub_y, W - 70.0f, sub_y + 16.0f,
         rgba(Theme::SubText, 0.85f), subtitle, 1);
    divider(AuthX, AuthX + AuthW, divider_y);
}

static void screen_wait_auth(const char *title, const char *subtitle, const char *wait_text,
                             ImU32 wait_color, const char *err, ImU32 err_color) {
    auth_header(title, subtitle, 44.0f, 23.0f, 74.0f, 99.0f, 126.0f);
    char wt[192];
    snprintf(wt, sizeof(wt), "%s%s", wait_text, dots());
    text(g_lr_bold, 12.5f, 90.0f, 160.0f, W - 30.0f, 182.0f, wait_color, wt, 1);
    progress_moving(AuthCX - 120.0f, 214.0f, 240.0f);
    if (err && err[0]) {
        wrapped(g_lr_ui, 10.5f, AuthX, 240.0f, AuthX + AuthW, err_color, err);
    } else {
        text(g_lr_ui, 10.0f, 140.0f, 244.0f, W - 80.0f, 260.0f,
             rgba(Theme::Muted), "Aguarde um instante...", 1);
    }
}

static void screen_login() {
    auth_header("Brasa Cheats", "Loader do RobRun · acesso com ID do Discord",
                44.0f, 23.0f, 74.0f, 99.0f, 126.0f);
    const float x = AuthX, w = AuthW;
    text(g_lr_bold, 9.5f, x, 136.0f, x + w, 150.0f, rgba(Theme::SubText, 0.92f), "ID DO DISCORD", 0);
    const bool e1 = input_field(1, "##lu", "Digite o seu ID do Discord",
                                x, 152.0f, w, 34.0f, g_login_discord, sizeof(g_login_discord), false);
    text(g_lr_bold, 9.5f, x, 196.0f, x + w, 210.0f, rgba(Theme::SubText, 0.92f), "SENHA", 0);
    const bool e2 = input_field(2, "##lp", "Digite a sua senha",
                                x, 212.0f, w, 34.0f, g_login_pass, sizeof(g_login_pass), true);
    static const char kLoginBtn = 0;
    const bool clicked = button(&kLoginBtn, x, 260.0f, x + w, 298.0f, "ENTRAR",
                                nullptr, 0, true, true);
    if (clicked || e1 || e2) {
        if (g_login_discord[0] && g_login_pass[0]) {
            start_login();
        } else {
            strcpy_s(g_auth_err, "Preencha o ID do Discord e a senha.");
        }
    }
    if (g_auth_err[0]) {
        wrapped(g_lr_ui, 10.5f, x, 306.0f, x + w, rgba(Theme::Danger), g_auth_err);
    } else if (g_update_notice[0]) {
        wrapped(g_lr_ui, 10.5f, x, 306.0f, x + w, rgba(Theme::Warn), g_update_notice);
    }
    divider(x, x + w, 356.0f);
    const char *lead = "Ainda não tem conta?";
    const char *link = "Criar conta";
    const float w1 = measure(g_lr_ui, 11.5f, lead).x;
    const float w2 = measure(g_lr_bold, 11.5f, link).x;
    const float total = w1 + 7.0f + w2;
    const float fx = AuthCX - total * 0.5f;
    const float fy = 364.0f;
    text(g_lr_ui, 11.5f, fx, fy, fx + w1 + 2.0f, fy + 24.0f, rgba(Theme::Muted), lead, 0);
    const float lx = fx + w1 + 7.0f;
    static const char kLoginLink = 0;
    Hit lh = hit_region(&kLoginLink, lx - 6.0f, fy - 2.0f, lx + w2 + 8.0f, fy + 24.0f, true);
    const float hv = hover_anim(&kLoginLink, lh.hovered);
    text(g_lr_bold, 11.5f, lx, fy, lx + w2 + 4.0f, fy + 24.0f,
         mixc(rgba(Theme::Info), rgba(Theme::White), hv), link, 0);
    if (lh.clicked) {
        g_auth_err[0] = 0;
        set_state(S_REGISTER);
    }
}

static void screen_register() {
    auth_header("Criar Conta", "Cadastre sua chave de acesso",
                36.0f, 20.0f, 60.0f, 84.0f, 106.0f);
    const float x = AuthX, w = AuthW;
    text(g_lr_bold, 9.5f, x, 114.0f, x + w, 127.0f, rgba(Theme::SubText, 0.92f), "CHAVE DE ACESSO", 0);
    const bool e1 = input_field(11, "##rk", "BRASA-XXXX-XXXX-XXXX",
                                x, 129.0f, w, 30.0f, g_reg_key, sizeof(g_reg_key), false);
    text(g_lr_bold, 9.5f, x, 167.0f, x + w, 180.0f, rgba(Theme::SubText, 0.92f), "ID DO DISCORD", 0);
    const bool e2 = input_field(12, "##rd", "Digite o seu ID do Discord",
                                x, 182.0f, w, 30.0f, g_reg_discord, sizeof(g_reg_discord), false);
    text(g_lr_bold, 9.5f, x, 220.0f, x + w, 233.0f, rgba(Theme::SubText, 0.92f), "SENHA", 0);
    const bool e3 = input_field(13, "##rp", "Crie uma senha",
                                x, 235.0f, w, 30.0f, g_reg_pass, sizeof(g_reg_pass), true);
    static const char kRegBtn = 0;
    const bool clicked = button(&kRegBtn, x, 275.0f, x + w, 311.0f, "CADASTRAR",
                                nullptr, 0, true, true);
    if (clicked || e1 || e2 || e3) {
        if (g_reg_key[0] && g_reg_discord[0] && g_reg_pass[0]) {
            start_register();
        } else {
            strcpy_s(g_auth_err, "Preencha todos os campos para criar a conta.");
        }
    }
    if (g_auth_err[0])
        wrapped(g_lr_ui, 10.5f, x, 317.0f, x + w, rgba(Theme::Danger), g_auth_err);
    divider(x, x + w, 354.0f);
    const char *link = "< Voltar";
    const float w2 = measure(g_lr_bold, 11.5f, link).x;
    const float lx = AuthCX - w2 * 0.5f;
    const float fy = 362.0f;
    static const char kRegLink = 0;
    Hit lh = hit_region(&kRegLink, lx - 8.0f, fy - 2.0f, lx + w2 + 10.0f, fy + 24.0f, true);
    const float hv = hover_anim(&kRegLink, lh.hovered);
    text(g_lr_bold, 11.5f, lx, fy, lx + w2 + 4.0f, fy + 24.0f,
         mixc(rgba(Theme::Info), rgba(Theme::White), hv), link, 0);
    if (lh.clicked) {
        g_auth_err[0] = 0;
        set_state(S_LOGIN);
    }
}

// ---------------------------------------------------------------------------
// Main layout: two columns of cards
// ---------------------------------------------------------------------------
static void logout_to_login() {
    wchar_t path[MAX_PATH] = {};
    get_creds_path(path, MAX_PATH);
    if (path[0]) DeleteFileW(path);
    g_have_saved_creds = false;
    g_login_pass[0] = 0;
    g_auth_err[0] = 0;
    g_username[0] = 0;
    g_plan[0] = 0;
    g_days = 0;
    g_avatar_url[0] = 0;
    g_lr_active_field = 0;
    g_lr_page = 0;
    set_state(S_LOGIN);
}

static void screen_account_page() {
    draw_header("Conta", "Informações da sua conta Brasa Cheats");
    section(LeftX, LeftRight, 66.0f, "Conta");
    panel(LeftX, 86.0f, LeftRight, 362.0f);

    const float cx = (LeftX + LeftRight) * 0.5f;
    avatar_round(cx, 128.0f, 28.0f, 0.85f, 1.6f, 0.35f);
    chip(LeftRight - 12.0f, 98.0f, "Ativo", rgba(Theme::Success));

    char uname[80];
    fit_text(g_lr_bold, 15.0f, g_username[0] ? g_username : "Conta", 212.0f, uname, sizeof(uname));
    text(g_lr_bold, 15.0f, LeftX + 12.0f, 164.0f, LeftRight - 12.0f, 184.0f,
         rgba(Theme::White), uname, 1);
    char pline[96];
    const char *pl = friendly_plan_label(g_plan);
    fit_text(g_lr_ui, 11.0f, (pl && pl[0]) ? pl : "Acesso vinculado", 212.0f, pline, sizeof(pline));
    text(g_lr_ui, 11.0f, LeftX + 12.0f, 185.0f, LeftRight - 12.0f, 201.0f,
         rgba(Theme::AccentSoft, 0.95f), pline, 1);
    divider(LeftX + 12.0f, LeftRight - 12.0f, 208.0f);

    const float lx = LeftX + 14.0f, rx = LeftRight - 14.0f;
    text(g_lr_ui, 10.0f, lx, 216.0f, rx, 230.0f, rgba(Theme::Muted), "ID do Discord", 0);
    {
        char idv[80];
        fit_text(g_lr_bold, 10.5f, g_login_discord[0] ? g_login_discord : "—", 140.0f, idv, sizeof(idv));
        text(g_lr_bold, 10.5f, lx + 86.0f, 216.0f, rx, 230.0f, rgba(Theme::Text), idv, 2);
    }
    divider(lx, rx, 236.0f);
    text(g_lr_ui, 10.0f, lx, 244.0f, rx, 258.0f, rgba(Theme::Muted), "Plano", 0);
    {
        char pv[96];
        fit_text(g_lr_bold, 10.5f, (pl && pl[0]) ? pl : "—", 140.0f, pv, sizeof(pv));
        text(g_lr_bold, 10.5f, lx + 86.0f, 244.0f, rx, 258.0f, rgba(Theme::Text), pv, 2);
    }
    divider(lx, rx, 264.0f);
    text(g_lr_ui, 10.0f, lx, 272.0f, rx, 286.0f, rgba(Theme::Muted), "Dias restantes", 0);
    {
        char dv[32];
        if (g_days >= 36000) strcpy_s(dv, "Vitalício");
        else if (g_days == 1) strcpy_s(dv, "1 dia");
        else snprintf(dv, sizeof(dv), "%d dias", g_days > 0 ? g_days : 0);
        text(g_lr_bold, 10.5f, lx + 110.0f, 272.0f, rx, 286.0f, rgba(Theme::Text), dv, 2);
    }
    divider(lx, rx, 292.0f);
    text(g_lr_ui, 10.0f, lx, 300.0f, rx, 314.0f, rgba(Theme::Muted), "Status", 0);
    chip(rx, 296.0f, "Conectado", rgba(Theme::Success));

    static const char kLogout = 0;
    if (button(&kLogout, lx, 324.0f, rx, 354.0f, "Sair da conta", Icons::Back,
               1, true, false)) {
        logout_to_login();
    }

    // ---- right column ----
    section(RightX, RightRight, 66.0f, "Ações");
    static const char kAcctHome = 0;
    if (button(&kAcctHome, RightX, 86.0f, RightRight, 120.0f, "Voltar ao início",
               Icons::Back, 2, true, false)) {
        g_lr_page = 0;
    }
    static const char kAcctKey = 0;
    if (button(&kAcctKey, RightX, 128.0f, RightRight, 162.0f, "Tecla do menu",
               Icons::Keyboard, 2, true, false)) {
        set_state(S_KEYBIND);
    }
    section(RightX, RightRight, 180.0f, "Dica");
    tip_panel(RightX, 198.0f, RightRight - RightX, 70.0f, rgba(Theme::AccentSoft), Icons::Info,
              "Sua conta é vinculada ao ID do Discord. Não compartilhe sua senha com ninguém.");
}

static void screen_requirements_page() {
    draw_header("Requisitos", "Verificação automática do computador");
    ensure_prereqs();
    const PrereqResult &p = g_prereq;
    const bool all_ok = all_prereqs_ok();

    section(LeftX, LeftRight, 66.0f, "Status");
    status_panel(LeftX, 86.0f, LeftRight - LeftX, 70.0f,
                 all_ok ? rgba(Theme::Success) : rgba(Theme::Warn),
                 all_ok ? Icons::Check : Icons::Warning,
                 all_ok ? "Tudo pronto" : "Verifique os itens",
                 all_ok ? "Computador pronto para iniciar." : "Corrija os itens pendentes.",
                 all_ok ? "Pronto" : "Atenção");

    section(LeftX, LeftRight, 166.0f, "Ações");
    static const char kReqStart = 0;
    if (button(&kReqStart, LeftX, 184.0f, LeftRight, 224.0f, "INICIAR", Icons::Play,
               0, all_ok, true)) {
        set_state(S_KEYBIND);
    }
    static const char kReqRefresh = 0;
    if (button(&kReqRefresh, LeftX, 230.0f, LeftRight, 264.0f, "Verificar novamente",
               Icons::Refresh, 2, true, false)) {
        refresh_prereqs();
    }
    static const char kReqBack = 0;
    if (button(&kReqBack, LeftX, 270.0f, LeftRight, 304.0f, "Voltar ao início",
               Icons::Back, 2, true, false)) {
        g_lr_page = 0;
    }
    wrapped(g_lr_ui, 10.0f, LeftX, 314.0f, LeftRight, rgba(Theme::Muted),
            "A verificação é atualizada automaticamente a cada 1,5 segundo.");

    // ---- right column ----
    section(RightX, RightRight, 66.0f, "Requisitos");
    panel(RightX, 86.0f, RightRight, 362.0f);
    struct ReqRow { const char *title; const char *desc; bool ok; };
    ReqRow rows[4] = {
        { g_windows_compat_label[0] ? g_windows_compat_label : "Windows compatível",
          "Build do Windows verificada", g_windows_compatible },
        { "Visual C++ instalado", "Runtime necessário para o loader", p.vcrt },
        { "Defender desativado", "Proteção em tempo real pausada", p.defender },
        { "ROB RUN fechado", "Nenhum processo do jogo em execução", p.game_closed },
    };
    for (int i = 0; i < 4; ++i) {
        const float ry = 100.0f + (float)i * 56.0f;
        const ImU32 stripe = rows[i].ok ? rgba(Theme::Success) : rgba(Theme::Danger);
        icon_tile(RightX + 12.0f, ry, 24.0f, stripe,
                  rows[i].ok ? Icons::Check : Icons::Warning);
        const char *st = rows[i].ok ? "OK" : "Pendente";
        const float cw = measure(g_lr_bold, 10.0f, st).x + 16.0f;
        char title[80], desc[96];
        const float tw = RightRight - 12.0f - cw - 12.0f - (RightX + 44.0f);
        fit_text(g_lr_bold, 11.5f, rows[i].title, tw, title, sizeof(title));
        fit_text(g_lr_ui, 9.5f, rows[i].desc, tw, desc, sizeof(desc));
        text(g_lr_bold, 11.5f, RightX + 44.0f, ry - 2.0f, RightRight - 12.0f, ry + 16.0f,
             rgba(Theme::White), title, 0);
        text(g_lr_ui, 9.5f, RightX + 44.0f, ry + 15.0f, RightRight - 12.0f, ry + 30.0f,
             rgba(Theme::Muted), desc, 0);
        chip(RightRight - 12.0f, ry + 3.0f, st, stripe);
        if (i < 3) divider(RightX + 12.0f, RightRight - 12.0f, ry + 40.0f);
    }
    divider(RightX + 12.0f, RightRight - 12.0f, 336.0f);
    wrapped(g_lr_ui, 10.0f, RightX + 14.0f, 344.0f, RightRight - 14.0f,
            all_ok ? rgba(Theme::SubText) : rgba(Theme::AccentSoft, 0.92f),
            all_ok ? "Tudo certo! Você já pode iniciar o Brasa Cheats."
                   : "Corrija os itens pendentes para liberar o INICIAR.");
}

static void screen_connected() {
    ensure_prereqs();
    if (g_lr_page == 1) { screen_account_page(); return; }
    if (g_lr_page == 2) { screen_requirements_page(); return; }
    draw_header("Brasa Cheats", "RobRun · pronto para iniciar");
    const PrereqResult &p = g_prereq;
    const bool all_ok = all_prereqs_ok();

    // ---- left column ----
    section(LeftX, LeftRight, 66.0f, "Status");
    status_panel(LeftX, 86.0f, LeftRight - LeftX, 70.0f,
                 all_ok ? rgba(Theme::Success) : rgba(Theme::Warn),
                 all_ok ? Icons::Check : Icons::Warning,
                 all_ok ? "Tudo pronto" : "Verifique os itens",
                 all_ok ? "Computador pronto para iniciar." : "Corrija os itens pendentes.",
                 all_ok ? "Pronto" : "Atenção");

    section(LeftX, LeftRight, 166.0f, "Ações");
    static const char kStart = 0;
    if (button(&kStart, LeftX, 184.0f, LeftRight, 224.0f, "INICIAR", Icons::Play,
               0, all_ok, true)) {
        set_state(S_KEYBIND);
    }
    static const char kMainClose = 0;
    if (button(&kMainClose, LeftX, 230.0f, LeftRight, 264.0f, "Fechar", Icons::Close,
               2, true, false)) {
        PostQuitMessage(0);
    }
    if (all_ok)
        wrapped(g_lr_ui, 10.0f, LeftX, 272.0f, LeftRight, rgba(Theme::Muted),
                "O driver será preparado antes de abrir o jogo.");
    else
        wrapped(g_lr_ui, 10.0f, LeftX, 272.0f, LeftRight, rgba(Theme::AccentSoft, 0.92f),
                "Resolva os itens pendentes para liberar o INICIAR.");

    section(LeftX, LeftRight, 292.0f, "Dica");
    tip_panel(LeftX, 310.0f, LeftRight - LeftX, 52.0f, rgba(Theme::AccentSoft), Icons::Info,
              "O overlay abre dentro do jogo com a tecla escolhida.");

    // ---- right column ----
    section(RightX, RightRight, 66.0f, "Requisitos");
    panel(RightX, 86.0f, RightRight, 278.0f);
    icon_tile(RightX + 12.0f, 94.0f, 26.0f, rgba(Theme::AccentSoft), Icons::Shield);
    text(g_lr_bold, 11.5f, RightX + 46.0f, 91.0f, RightRight - 12.0f, 109.0f,
         rgba(Theme::White), "Requisitos do computador", 0);
    text(g_lr_ui, 10.0f, RightX + 46.0f, 108.0f, RightRight - 12.0f, 122.0f,
         rgba(Theme::Muted), "Verificado automaticamente", 0);
    divider(RightX + 12.0f, RightRight - 12.0f, 124.0f);

    struct CheckRow { const char *label; bool ok; };
    CheckRow rows[4] = {
        { g_windows_compat_label[0] ? g_windows_compat_label : "Windows compatível", g_windows_compatible },
        { "Visual C++ instalado", p.vcrt },
        { "Defender desativado", p.defender },
        { "ROB RUN fechado", p.game_closed },
    };
    for (int i = 0; i < 4; ++i) {
        const float ry = 130.0f + (float)i * 21.0f;
        const float rl = RightX + 10.0f, rr = RightRight - 10.0f;
        fill(rl, ry, rr, ry + 19.0f, 7.0f, rgba(Theme::Row, 0.55f));
        const ImU32 stripe = rows[i].ok ? rgba(Theme::Success) : rgba(Theme::Danger);
        fill(rl + 1.5f, ry + 3.5f, rl + 4.0f, ry + 15.5f, 1.25f, stripe);
        const char *st = rows[i].ok ? "OK" : "Pendente";
        const float cw = measure(g_lr_bold, 10.0f, st).x + 16.0f;
        char lbl[80];
        fit_text(g_lr_ui, 10.0f, rows[i].label, (rr - 6.0f - cw - 6.0f) - (rl + 10.0f), lbl, sizeof(lbl));
        text(g_lr_ui, 10.0f, rl + 10.0f, ry, rr - 8.0f, ry + 19.0f, rgba(Theme::Text), lbl, 0);
        chip(rr - 6.0f, ry + 0.5f, st, stripe);
    }
    divider(RightX + 12.0f, RightRight - 12.0f, 222.0f);
    if (all_ok)
        wrapped(g_lr_ui, 10.0f, RightX + 12.0f, 230.0f, RightRight - 12.0f,
                rgba(Theme::SubText), "Tudo certo! Você já pode iniciar o Brasa Cheats.");
    else
        wrapped(g_lr_ui, 10.0f, RightX + 12.0f, 230.0f, RightRight - 12.0f,
                rgba(Theme::AccentSoft, 0.92f), "Corrija os itens pendentes acima para liberar o botão INICIAR.");

    section(RightX, RightRight, 288.0f, "Conta");
    account_panel(RightX, 306.0f, RightRight - RightX, 56.0f);
}

static void screen_keybind() {
    draw_header("Tecla do menu", "Escolha a tecla que abre o menu");

    // Keys the user may pick. Excludes modifiers, Escape, Enter, etc.
    static const struct { int vk; } kPickable[] = {
        {VK_INSERT},{VK_DELETE},{VK_HOME},{VK_END},{VK_PRIOR},{VK_NEXT},
        {VK_F1},{VK_F2},{VK_F3},{VK_F4},{VK_F5},{VK_F6},
        {VK_F7},{VK_F8},{VK_F9},{VK_F10},{VK_F11},{VK_F12},
        {'A'},{'B'},{'C'},{'D'},{'E'},{'F'},{'G'},{'H'},{'I'},{'J'},{'K'},
        {'L'},{'M'},{'N'},{'O'},{'P'},{'Q'},{'R'},{'S'},{'T'},{'U'},{'V'},
        {'W'},{'X'},{'Y'},{'Z'},
        {VK_NUMPAD0},{VK_NUMPAD1},{VK_NUMPAD2},{VK_NUMPAD3},{VK_NUMPAD4},
        {VK_NUMPAD5},{VK_NUMPAD6},{VK_NUMPAD7},{VK_NUMPAD8},{VK_NUMPAD9},
    };
    static bool prev_down[sizeof(kPickable) / sizeof(kPickable[0])] = {};
    for (int i = 0; i < (int)(sizeof(kPickable) / sizeof(kPickable[0])); ++i) {
        const bool down = (GetAsyncKeyState(kPickable[i].vk) & 0x8000) != 0;
        if (down && !prev_down[i]) g_menu_vk = kPickable[i].vk;
        prev_down[i] = down;
    }

    // ---- left column ----
    section(LeftX, LeftRight, 66.0f, "Tecla do menu");
    panel(LeftX, 86.0f, LeftRight, 178.0f);
    fill(LeftX + 14.0f, 96.0f, LeftRight - 14.0f, 150.0f, 10.0f, rgba(Theme::Row, 0.85f));
    stroke(LeftX + 14.0f, 96.0f, LeftRight - 14.0f, 150.0f, 10.0f, rgba(Theme::Accent, 0.45f), 1.0f);
    text(g_lr_bold, 21.0f, LeftX + 14.0f, 98.0f, LeftRight - 14.0f, 132.0f,
         rgba(Theme::White), menu_vk_name(g_menu_vk), 1);
    text(g_lr_ui, 9.5f, LeftX + 14.0f, 132.0f, LeftRight - 14.0f, 146.0f,
         rgba(Theme::Muted), "Pressione outra tecla para trocar", 1);

    section(LeftX, LeftRight, 188.0f, "Ações");
    static const char kKeyOk = 0;
    if (button(&kKeyOk, LeftX, 206.0f, LeftRight, 246.0f, "CONFIRMAR", Icons::Check,
               0, true, true)) {
        save_menu_key(g_menu_vk);
        begin_launch_status_check();
    }
    static const char kKeyBack = 0;
    if (button(&kKeyBack, LeftX, 252.0f, LeftRight, 286.0f, "Voltar", Icons::Back,
               2, true, false)) {
        g_lr_page = 0;
        set_state(S_CONNECTED);
    }
    wrapped(g_lr_ui, 10.0f, LeftX, 298.0f, LeftRight, rgba(Theme::Muted),
            "Escolha a tecla que abre e fecha o menu dentro do jogo. Ela fica salva neste computador.");

    // ---- right column ----
    section(RightX, RightRight, 66.0f, "Como funciona");
    static const char *const titles[3] = { "Escolha a tecla", "Confirme", "Abra o ROB RUN" };
    static const char *const descs[3] = {
        "Pressione a tecla que você quer usar dentro do jogo.",
        "A tecla fica salva e o loader verifica o serviço.",
        "O menu do Brasa Cheats abre com a tecla escolhida.",
    };
    steps_panel(RightX, 86.0f, RightRight, 278.0f, titles, descs, 3);
    section(RightX, RightRight, 288.0f, "Dica");
    tip_panel(RightX, 306.0f, RightRight - RightX, 56.0f, rgba(Theme::AccentSoft), Icons::Info,
              "Evite teclas usadas pelo jogo para não abrir o menu sem querer.");
}

static void screen_launch_status() {
    draw_header("Verificação", "Conferindo o serviço antes de iniciar");
    section(LeftX, LeftRight, 66.0f, "Status");
    panel(LeftX, 86.0f, LeftRight, 176.0f);
    icon_tile(LeftX + 12.0f, 100.0f, 30.0f, rgba(Theme::AccentSoft), Icons::Refresh);
    char wt[96];
    snprintf(wt, sizeof(wt), "Verificando o serviço%s", dots());
    text(g_lr_bold, 12.5f, LeftX + 52.0f, 96.0f, LeftRight - 12.0f, 118.0f,
         rgba(Theme::White), wt, 0);
    wrapped(g_lr_ui, 10.0f, LeftX + 52.0f, 120.0f, LeftRight - 12.0f,
            rgba(Theme::SubText), "Aguarde enquanto conferimos a disponibilidade do serviço.");
    progress_moving(LeftX + 12.0f, 156.0f, LeftRight - LeftX - 24.0f);

    section(RightX, RightRight, 66.0f, "Conta");
    account_panel(RightX, 86.0f, RightRight - RightX, 56.0f);
    section(RightX, RightRight, 166.0f, "Dica");
    tip_panel(RightX, 184.0f, RightRight - RightX, 86.0f, rgba(Theme::AccentSoft), Icons::Info,
              "O estado do serviço é conferido no servidor antes de cada etapa importante do loader.");
}

static void screen_load_driver() {
    if (g_driver_load_failed) {
        const bool reboot_req = g_driver_reboot_required ||
            g_driver_service_error == ERROR_SUCCESS_REBOOT_REQUIRED;
        draw_header("Driver", "Não foi possível preparar o driver");
        section(LeftX, LeftRight, 66.0f, "Status");
        panel(LeftX, 86.0f, LeftRight, 176.0f);
        icon_tile(LeftX + 12.0f, 100.0f, 30.0f,
                  reboot_req ? rgba(Theme::Warn) : rgba(Theme::Danger),
                  reboot_req ? Icons::Refresh : Icons::Warning);
        text(g_lr_bold, 12.5f, LeftX + 52.0f, 96.0f, LeftRight - 12.0f, 118.0f,
             rgba(Theme::White), reboot_req ? "Reinício necessário" : "Driver não iniciou", 0);
        wrapped(g_lr_ui, 10.0f, LeftX + 52.0f, 120.0f, LeftRight - 12.0f,
                rgba(Theme::SubText),
                reboot_req
                    ? "O driver foi atualizado, mas só funciona depois de reiniciar o computador."
                    : "Não foi possível iniciar o driver do Brasa Cheats.");
        section(LeftX, LeftRight, 186.0f, "Detalhes");
        panel(LeftX, 204.0f, LeftRight, 340.0f);
        const char *how = reboot_req
            ? "Feche o loader, reinicie o computador e abra o loader novamente."
            : "Os detalhes técnicos foram salvos no arquivo loader_driver.log.";
        const float th = wrapped(g_lr_ui, 10.0f, LeftX + 14.0f, 214.0f, LeftRight - 14.0f,
                                 rgba(Theme::SubText), how);
        float ly = 214.0f + th + 8.0f;
        char code[96];
        snprintf(code, sizeof(code), "Código do erro: %lu", (unsigned long)g_driver_service_error);
        text(g_lr_ui, 10.0f, LeftX + 14.0f, ly, LeftRight - 14.0f, ly + 15.0f,
             rgba(Theme::SubText), code, 0);
        ly += 18.0f;
        text(g_lr_ui, 10.0f, LeftX + 14.0f, ly, LeftRight - 14.0f, ly + 15.0f,
             rgba(Theme::Muted), "Abra um ticket no Discord e envie os arquivos de log.", 0);
        ly += 18.0f;
        char db[28];
        text(g_lr_bold, 10.0f, LeftX + 14.0f, ly, LeftRight - 14.0f, ly + 16.0f,
             rgba(Theme::Info), discord_url(db), 0);

        section(RightX, RightRight, 66.0f, "Conta");
        account_panel(RightX, 86.0f, RightRight - RightX, 56.0f);
        section(RightX, RightRight, 166.0f, "Ajuda");
        tip_panel(RightX, 184.0f, RightRight - RightX, 86.0f, rgba(Theme::AccentSoft), Icons::Info,
                  "Envie os arquivos de log no ticket para agilizar o atendimento da equipe.");
        return;
    }

    draw_header("Preparando", "Carregando o driver do Brasa Cheats");
    section(LeftX, LeftRight, 66.0f, "Status");
    int pct = (int)(g_load_progress * 100.0f + 0.5f);
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    char pct_t[12];
    snprintf(pct_t, sizeof(pct_t), "%d%%", pct);
    status_panel(LeftX, 86.0f, LeftRight - LeftX, 70.0f, rgba(Theme::AccentSoft), Icons::Refresh,
                 "Carregando driver", "Mantenha o loader aberto.", pct_t);

    section(LeftX, LeftRight, 166.0f, "Progresso");
    panel(LeftX, 184.0f, LeftRight, 226.0f);
    {
        const float bx = LeftX + 12.0f, bw = LeftRight - LeftX - 24.0f, by = 201.0f;
        fill(bx, by, bx + bw, by + 8.0f, 4.0f, rgba(Theme::Track));
        const float fw = bw * clampf(g_load_progress, 0.0f, 1.0f);
        if (fw > 1.0f) fill(bx, by, bx + fw, by + 8.0f, 4.0f, rgba(Theme::Accent));
    }

    section(LeftX, LeftRight, 236.0f, "Dica");
    tip_panel(LeftX, 254.0f, LeftRight - LeftX, 96.0f, rgba(Theme::Warn), Icons::Warning,
              "Mantenha o jogo fechado durante a preparação. O driver é instalado automaticamente e verificado antes de abrir o overlay.");

    section(RightX, RightRight, 66.0f, "Andamento");
    log_panel(RightX, 86.0f, RightRight - RightX, 276.0f, "Etapas da preparação",
              "Acompanhe em tempo real", g_load_lines);
}

static void screen_policy_fix() {
    draw_header("Ajuste do Windows", "Política de segurança do driver");
    const LONG result = InterlockedCompareExchange(&g_policy_fix_result, 0, 0);
    std::vector<std::string> lines;
    AcquireSRWLockShared(&g_policy_fix_lock);
    lines = g_policy_fix_lines;
    ReleaseSRWLockShared(&g_policy_fix_lock);

    section(LeftX, LeftRight, 66.0f, "Status");
    panel(LeftX, 86.0f, LeftRight, 176.0f);
    if (result == 0) {
        icon_tile(LeftX + 12.0f, 100.0f, 30.0f, rgba(Theme::Warn), Icons::Warning);
        char wt[96];
        snprintf(wt, sizeof(wt), "Ajustando o Windows%s", dots());
        text(g_lr_bold, 12.5f, LeftX + 52.0f, 96.0f, LeftRight - 12.0f, 118.0f,
             rgba(Theme::White), wt, 0);
        wrapped(g_lr_ui, 10.0f, LeftX + 52.0f, 120.0f, LeftRight - 12.0f,
                rgba(Theme::SubText),
                "Uma política de segurança bloqueou o driver. Desativando automaticamente...");
        progress_moving(LeftX + 12.0f, 156.0f, LeftRight - LeftX - 24.0f);
        section(LeftX, LeftRight, 186.0f, "Ações");
        wrapped(g_lr_ui, 10.0f, LeftX, 204.0f, LeftRight, rgba(Theme::Muted),
                "Aguarde enquanto o ajuste é aplicado automaticamente.");
    } else {
        icon_tile(LeftX + 12.0f, 100.0f, 30.0f, rgba(Theme::Success), Icons::Check);
        text(g_lr_bold, 12.5f, LeftX + 52.0f, 96.0f, LeftRight - 12.0f, 118.0f,
             rgba(Theme::White), "Política desativada", 0);
        wrapped(g_lr_ui, 10.0f, LeftX + 52.0f, 120.0f, LeftRight - 12.0f,
                rgba(Theme::SubText),
                "Tudo certo! Agora é necessário reiniciar o computador para o driver funcionar.");
        section(LeftX, LeftRight, 186.0f, "Ações");
        static const char kReboot = 0;
        if (button(&kReboot, LeftX, 204.0f, LeftRight, 244.0f, "Reiniciar agora",
                   Icons::Refresh, 0, true, true)) {
            g_policy_fix_force_now = true;
        }
        const uint64_t done = g_policy_fix_done_ms;
        const uint64_t now = now_ms();
        int remaining = 0;
        if (done && now < done + 10000ull)
            remaining = (int)(((done + 10000ull) - now + 999ull) / 1000ull);
        char cd[160];
        snprintf(cd, sizeof(cd),
                 "O computador será reiniciado automaticamente em %d segundo%s.",
                 remaining, remaining == 1 ? "" : "s");
        wrapped(g_lr_ui, 10.0f, LeftX, 252.0f, LeftRight, rgba(Theme::AccentSoft, 0.92f), cd);
    }

    section(RightX, RightRight, 66.0f, "Andamento");
    log_panel(RightX, 86.0f, RightRight - RightX, 276.0f, "Etapas do ajuste",
              "Acompanhe em tempo real", lines);
}

static void screen_error() {
    draw_header("Erro", "Não foi possível continuar");
    section(LeftX, LeftRight, 66.0f, "Erro");
    panel(LeftX, 86.0f, LeftRight, 174.0f);
    icon_tile(LeftX + 12.0f, 100.0f, 30.0f, rgba(Theme::Danger), Icons::Warning);
    const char *etitle = g_error_title[0] ? g_error_title : "Não foi possível continuar";
    wrapped(g_lr_bold, 12.0f, LeftX + 52.0f, 96.0f, LeftRight - 12.0f, rgba(Theme::White), etitle);
    {
        char code[112];
        snprintf(code, sizeof(code), "Código do erro: %s",
                 g_error_code[0] ? g_error_code : "—");
        char fitted[112];
        fit_text(g_lr_ui, 10.0f, code, LeftRight - LeftX - 24.0f, fitted, sizeof(fitted));
        text(g_lr_ui, 10.0f, LeftX + 12.0f, 152.0f, LeftRight - 12.0f, 168.0f,
             rgba(Theme::SubText), fitted, 0);
    }

    section(LeftX, LeftRight, 184.0f, "Ações");
    static const char kErrClose = 0;
    if (button(&kErrClose, LeftX, 202.0f, LeftRight, 242.0f, "Fechar", Icons::Close,
               0, true, false)) {
        PostQuitMessage(0);
    }
    wrapped(g_lr_ui, 10.0f, LeftX, 252.0f, LeftRight, rgba(Theme::Muted),
            "Ainda com problemas? Abra um ticket no Discord.");
    section(LeftX, LeftRight, 292.0f, "Suporte");
    panel(LeftX, 310.0f, LeftRight, 362.0f);
    icon_tile(LeftX + 10.0f, 323.0f, 24.0f, rgba(Theme::Info), Icons::Info);
    text(g_lr_ui, 10.0f, LeftX + 42.0f, 316.0f, LeftRight - 10.0f, 334.0f,
         rgba(Theme::SubText), "Fale com a equipe no Discord", 0);
    {
        char db[28];
        text(g_lr_bold, 10.5f, LeftX + 42.0f, 334.0f, LeftRight - 10.0f, 352.0f,
             rgba(Theme::Info), discord_url(db), 0);
    }

    // ---- right column: description + solution ----
    float top = 66.0f;
    if (g_error_desc[0]) {
        section(RightX, RightRight, top, "O que aconteceu");
        float h1 = wrapped_h(g_lr_ui, 10.5f, g_error_desc, RightRight - RightX - 24.0f) + 24.0f;
        if (h1 < 48.0f) h1 = 48.0f;
        if (h1 > 176.0f) h1 = 176.0f;
        panel(RightX, top + 20.0f, RightRight, top + 20.0f + h1);
        g_lr.dl->PushClipRect(P(RightX + 8.0f, top + 24.0f),
                              P(RightRight - 8.0f, top + 16.0f + h1), true);
        wrapped(g_lr_ui, 10.5f, RightX + 12.0f, top + 32.0f, RightRight - 12.0f,
                rgba(Theme::SubText), g_error_desc);
        g_lr.dl->PopClipRect();
        top = top + 20.0f + h1 + 12.0f;
    }
    if (g_error_solution[0] && top < 330.0f) {
        section(RightX, RightRight, top, "Como resolver");
        const float ptop = top + 20.0f;
        const float avail = 362.0f - ptop;
        float h2 = wrapped_h(g_lr_ui, 10.5f, g_error_solution, RightRight - RightX - 24.0f) + 24.0f;
        if (h2 < 48.0f) h2 = 48.0f;
        if (h2 > avail) h2 = avail;
        panel(RightX, ptop, RightRight, ptop + h2);
        g_lr.dl->PushClipRect(P(RightX + 8.0f, ptop + 4.0f),
                              P(RightRight - 8.0f, ptop + h2 - 6.0f), true);
        wrapped(g_lr_ui, 10.5f, RightX + 12.0f, ptop + 12.0f, RightRight - 12.0f,
                rgba(Theme::Text), g_error_solution);
        g_lr.dl->PopClipRect();
    }
}

static void screen_wait_game() {
    draw_header("Aguardando o jogo", "Abra o ROB RUN para continuar");
    section(LeftX, LeftRight, 66.0f, "Status");
    status_panel(LeftX, 86.0f, LeftRight - LeftX, 70.0f, rgba(Theme::Success), Icons::Check,
                 "Driver pronto", "Abra o ROB RUN para continuar.", "Pronto");

    section(LeftX, LeftRight, 166.0f, "Ações");
    static const char kWgClose = 0;
    if (button(&kWgClose, LeftX, 184.0f, LeftRight, 218.0f, "Fechar", Icons::Close,
               2, true, false)) {
        PostQuitMessage(0);
    }
    wrapped(g_lr_ui, 10.0f, LeftX, 226.0f, LeftRight, rgba(Theme::AccentSoft, 0.92f),
            "O overlay abre automaticamente quando o ROB RUN iniciar.");

    section(LeftX, LeftRight, 292.0f, "Dica");
    tip_panel(LeftX, 310.0f, LeftRight - LeftX, 52.0f, rgba(Theme::AccentSoft), Icons::Info,
              "Deixe o ROB RUN em primeiro plano durante o carregamento.");

    section(RightX, RightRight, 66.0f, "Como funciona");
    static const char *const titles[3] = { "Abra o ROB RUN", "Aguarde a detecção", "Abra o menu" };
    static const char *const descs[3] = {
        "Inicie o jogo normalmente pelo Roblox.",
        "O loader identifica o jogo automaticamente.",
        "Pressione a tecla escolhida dentro do jogo.",
    };
    steps_panel(RightX, 86.0f, RightRight, 278.0f, titles, descs, 3);
    section(RightX, RightRight, 288.0f, "Conta");
    account_panel(RightX, 306.0f, RightRight - RightX, 56.0f);
}

static void screen_launching() {
    draw_header("Iniciando", "Abrindo o overlay dentro do jogo");
    section(LeftX, LeftRight, 66.0f, "Status");
    panel(LeftX, 86.0f, LeftRight, 176.0f);
    icon_tile(LeftX + 12.0f, 100.0f, 30.0f, rgba(Theme::AccentSoft), Icons::Play);
    char wt[96];
    snprintf(wt, sizeof(wt), "Abrindo o Brasa Cheats%s", dots());
    text(g_lr_bold, 12.5f, LeftX + 52.0f, 96.0f, LeftRight - 12.0f, 118.0f,
         rgba(Theme::White), wt, 0);
    wrapped(g_lr_ui, 10.0f, LeftX + 52.0f, 120.0f, LeftRight - 12.0f,
            rgba(Theme::SubText), "Abrindo o overlay dentro do jogo. Não feche o ROB RUN.");
    progress_moving(LeftX + 12.0f, 156.0f, LeftRight - LeftX - 24.0f);
    wrapped(g_lr_ui, 10.0f, LeftX, 190.0f, LeftRight, rgba(Theme::Muted),
            "O menu abre automaticamente quando o jogo carregar.");

    section(RightX, RightRight, 66.0f, "Conta");
    account_panel(RightX, 86.0f, RightRight - RightX, 56.0f);
    section(RightX, RightRight, 166.0f, "Dica");
    tip_panel(RightX, 184.0f, RightRight - RightX, 86.0f, rgba(Theme::AccentSoft), Icons::Info,
              "Se o menu não aparecer, pressione a tecla escolhida dentro do jogo.");
}

static void screen_game_running() {
    draw_header("Jogo aberto", "Feche o ROB RUN e tente novamente");
    section(LeftX, LeftRight, 66.0f, "Status");
    panel(LeftX, 86.0f, LeftRight, 166.0f);
    icon_tile(LeftX + 12.0f, 100.0f, 30.0f, rgba(Theme::Warn), Icons::Warning);
    text(g_lr_bold, 12.5f, LeftX + 52.0f, 96.0f, LeftRight - 12.0f, 118.0f,
         rgba(Theme::White), "O ROB RUN já está aberto", 0);
    wrapped(g_lr_ui, 10.0f, LeftX + 52.0f, 120.0f, LeftRight - 12.0f,
            rgba(Theme::SubText), "Feche o jogo completamente antes de abrir o loader novamente.");

    section(LeftX, LeftRight, 176.0f, "Ações");
    static const char kGrClose = 0;
    if (button(&kGrClose, LeftX, 194.0f, LeftRight, 234.0f, "Fechar", Icons::Close,
               0, true, false)) {
        PostQuitMessage(0);
    }
    wrapped(g_lr_ui, 10.0f, LeftX, 244.0f, LeftRight, rgba(Theme::Muted),
            "O driver não pode ser preparado com o jogo aberto.");

    section(RightX, RightRight, 66.0f, "Conta");
    account_panel(RightX, 86.0f, RightRight - RightX, 56.0f);
    section(RightX, RightRight, 166.0f, "Dica");
    tip_panel(RightX, 184.0f, RightRight - RightX, 86.0f, rgba(Theme::AccentSoft), Icons::Info,
              "Feche o ROB RUN pelo gerenciador de tarefas se ele não fechar normalmente.");
}

// ---------------------------------------------------------------------------
// Frame
// ---------------------------------------------------------------------------
static void render() {
    static int lr_prev_state = (int)g_state;
    if ((int)g_state != lr_prev_state) {
        if (g_state == S_CONNECTED && lr_prev_state != S_KEYBIND) g_lr_page = 0;
        lr_prev_state = (int)g_state;
    }
    const float fade_t = clampf((float)(now_ms() - g_state_enter_ms) / 180.0f, 0.0f, 1.0f);

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 10.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    g_lr.scale = g_ui_scale;
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(S(W), S(H)));
    ImGui::Begin("##root", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus |
                 ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    g_lr.dl = ImGui::GetWindowDrawList();
    g_lr.o = ImGui::GetWindowPos();
    g_lr.time = (float)(GetTickCount64() % 1000000ULL) / 1000.0f;
    g_lr.fade = 0.35f + 0.65f * fade_t;

    g_lr.dl->AddRectFilled(P(0.0f, 0.0f), P(W, H), rgba(Theme::Window));
    glow(W - 20.0f, -10.0f, 130.0f, 78.0f, Theme::Accent, 0.08f);
    particles();
    // Login/register and the pre-auth screens keep a clean, centred layout:
    // the navigation rail only exists after the account is authenticated.
    if (!auth_layout()) draw_sidebar();

    switch (g_state) {
    case S_STARTUP_CHECK:
        screen_wait_auth("Brasa Cheats", "Loader do RobRun · verificando o servidor",
                         "Conectando ao servidor", rgba(Theme::SubText), nullptr, 0);
        break;
    case S_UPDATING: {
        char wt[128];
        snprintf(wt, sizeof(wt), "Baixando e instalando a atualização v%s", g_update_version);
        screen_wait_auth("Atualizando", "Nova versão disponível", wt,
                         rgba(Theme::Warn), g_update_err, rgba(Theme::Danger));
        break;
    }
    case S_VALIDATING:
        screen_wait_auth("Brasa Cheats", "Loader do RobRun · acesso com ID do Discord",
                         g_is_registering ? "Criando conta" : "Autenticando",
                         rgba(Theme::SubText), nullptr, 0);
        break;
    case S_LOGIN:
        screen_login();
        break;
    case S_REGISTER:
        screen_register();
        break;
    case S_CONNECTED:
        screen_connected();
        break;
    case S_KEYBIND:
        screen_keybind();
        break;
    case S_LAUNCH_STATUS:
        screen_launch_status();
        break;
    case S_LOAD_DRIVER:
        screen_load_driver();
        break;
    case S_POLICY_FIX:
        screen_policy_fix();
        break;
    case S_ERROR:
        screen_error();
        break;
    case S_WAIT_GAME:
        screen_wait_game();
        break;
    case S_LAUNCHING:
        screen_launching();
        break;
    case S_GAME_RUNNING:
        screen_game_running();
        break;
    default:
        draw_header("Brasa Cheats", "RobRun");
        section(LeftX, LeftRight, 66.0f, "Status");
        status_panel(LeftX, 86.0f, LeftRight - LeftX, 70.0f, rgba(Theme::AccentSoft),
                     Icons::Refresh, "Preparando", "Aguarde um instante...", nullptr);
        break;
    }

    draw_chrome();
    stroke(0.5f, 0.5f, W - 0.5f, H - 0.5f, 10.0f, rgba(Theme::Accent, 0.28f), 1.0f);

    ImGui::End();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(3);
}

}  // namespace lr

// ---------------------------------------------------------------------------
// Entry points used by loader.cpp
// ---------------------------------------------------------------------------
static void loader_ui_load_fonts() {
    ImGuiIO &io = ImGui::GetIO();
    auto load = [&](const char *path, float size) -> ImFont* {
        const DWORD attr = GetFileAttributesA(path);
        if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY))
            return nullptr;
        ImFontConfig config = {};
        config.Flags |= ImFontFlags_NoLoadError;
        config.OversampleH = 2;
        config.OversampleV = 1;
        config.RasterizerMultiply = 1.08f;
        return io.Fonts->AddFontFromFileTTF(path, size, &config);
    };
    lr::g_lr_ui = load("C:\\Windows\\Fonts\\segoeui.ttf", 16.0f);
    lr::g_lr_bold = load("C:\\Windows\\Fonts\\segoeuib.ttf", 16.0f);
    if (!lr::g_lr_bold) lr::g_lr_bold = lr::g_lr_ui;
    if (!lr::g_lr_ui) lr::g_lr_ui = io.Fonts->AddFontDefault();
    lr::g_lr_icons = load("C:\\Windows\\Fonts\\segmdl2.ttf", 16.0f);
    if (!lr::g_lr_icons) lr::g_lr_icons = lr::g_lr_ui;
}

static void set_red_theme() {
    ImGuiStyle &s = ImGui::GetStyle();
    s.WindowRounding    = 10.0f;
    s.ChildRounding     = 8.0f;
    s.FrameRounding     = 8.0f;
    s.PopupRounding     = 8.0f;
    s.ScrollbarRounding = 6.0f;
    s.GrabRounding      = 6.0f;
    s.WindowPadding     = ImVec2(0.0f, 0.0f);
    s.FramePadding      = ImVec2(10.0f, 6.0f);
    s.ItemSpacing       = ImVec2(8.0f, 6.0f);
    s.WindowBorderSize  = 0.0f;
    s.FrameBorderSize   = 0.0f;
    ImVec4 *c = s.Colors;
    c[ImGuiCol_Text]               = ImVec4(239 / 255.0f, 233 / 255.0f, 234 / 255.0f, 1.00f);
    c[ImGuiCol_TextDisabled]       = ImVec4(126 / 255.0f, 106 / 255.0f, 111 / 255.0f, 1.00f);
    c[ImGuiCol_WindowBg]           = ImVec4(10 / 255.0f, 8 / 255.0f, 10 / 255.0f, 1.00f);
    c[ImGuiCol_ChildBg]            = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    c[ImGuiCol_PopupBg]            = ImVec4(13 / 255.0f, 10 / 255.0f, 12 / 255.0f, 1.00f);
    c[ImGuiCol_Border]             = ImVec4(36 / 255.0f, 23 / 255.0f, 27 / 255.0f, 1.00f);
    c[ImGuiCol_FrameBg]            = ImVec4(17 / 255.0f, 13 / 255.0f, 15 / 255.0f, 1.00f);
    c[ImGuiCol_FrameBgHovered]     = ImVec4(26 / 255.0f, 17 / 255.0f, 20 / 255.0f, 1.00f);
    c[ImGuiCol_FrameBgActive]      = ImVec4(53 / 255.0f, 21 / 255.0f, 27 / 255.0f, 1.00f);
    c[ImGuiCol_CheckMark]          = ImVec4(226 / 255.0f, 30 / 255.0f, 42 / 255.0f, 1.00f);
    c[ImGuiCol_SliderGrab]         = ImVec4(226 / 255.0f, 30 / 255.0f, 42 / 255.0f, 1.00f);
    c[ImGuiCol_SliderGrabActive]   = ImVec4(255 / 255.0f, 58 / 255.0f, 69 / 255.0f, 1.00f);
    c[ImGuiCol_Button]             = ImVec4(17 / 255.0f, 13 / 255.0f, 15 / 255.0f, 1.00f);
    c[ImGuiCol_ButtonHovered]      = ImVec4(26 / 255.0f, 17 / 255.0f, 20 / 255.0f, 1.00f);
    c[ImGuiCol_ButtonActive]       = ImVec4(53 / 255.0f, 21 / 255.0f, 27 / 255.0f, 1.00f);
    c[ImGuiCol_Header]             = ImVec4(53 / 255.0f, 21 / 255.0f, 27 / 255.0f, 0.72f);
    c[ImGuiCol_HeaderHovered]      = ImVec4(26 / 255.0f, 17 / 255.0f, 20 / 255.0f, 0.90f);
    c[ImGuiCol_HeaderActive]       = ImVec4(226 / 255.0f, 30 / 255.0f, 42 / 255.0f, 0.35f);
    c[ImGuiCol_ScrollbarBg]        = ImVec4(10 / 255.0f, 8 / 255.0f, 10 / 255.0f, 1.00f);
    c[ImGuiCol_ScrollbarGrab]      = ImVec4(42 / 255.0f, 27 / 255.0f, 31 / 255.0f, 1.00f);
    c[ImGuiCol_Separator]          = ImVec4(36 / 255.0f, 23 / 255.0f, 27 / 255.0f, 1.00f);
    c[ImGuiCol_PlotHistogram]      = ImVec4(226 / 255.0f, 30 / 255.0f, 42 / 255.0f, 1.00f);
}

static void render_frame() {
    lr::render();
}
