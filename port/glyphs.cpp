/* Button prompts that follow what the player holds.
 *
 * The title draws each face button of its prompts ("PRESS (triangle) FOR A
 * HEAVY HIT", Select / Back in the menus) from a texture of its own: 64x64,
 * DXT5 with mipmaps, a dark round button with the PlayStation symbol in its
 * colour. With an Xbox-layout controller, or on the keyboard, those symbols
 * name nothing the player can press.
 *
 * The toolkit's texture hook hands every upload of that shape here. The four
 * glyphs are recognised by a hash of their first level and, unless the mode
 * is PlayStation, redrawn in place: the same dark button with the Xbox
 * letter in its colour (cross A, circle B, square X, triangle Y), or a key
 * cap with the key the control is bound to (PS3_INPUT_MAP's [keyboard]).
 * Drawn here from simple shapes and a 5x7 dot font; no artwork is copied
 * from anywhere and none of the game's files is touched.
 *
 *   AFRO_BUTTON_ICONS=auto         (default) by the controller connected when
 *                                  the first glyph is uploaded: a PlayStation
 *                                  pad keeps the originals, any other pad
 *                                  gets Xbox letters, no pad gets the keys
 *                                  (on Android: the originals, as the
 *                                  on-screen pad shows PlayStation symbols).
 *                                  A headless run keeps the originals.
 *   AFRO_BUTTON_ICONS=playstation | xbox | keyboard
 *
 * The mode is settled once: a texture is uploaded once, so a controller
 * plugged in later does not change prompts already drawn. Only the four face
 * buttons are known; the shoulder buttons' glyphs have not been seen yet.
 */
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>

extern "C" {
typedef int  (*rsx_texture_hook_wants_fn)(uint32_t format, uint32_t w, uint32_t h, uint32_t levels);
typedef void (*rsx_texture_hook_replace_fn)(uint64_t id, uint32_t format, uint32_t level, uint32_t w, uint32_t h,
                                            uint8_t* data, uint32_t row_bytes, uint32_t rows);
void rsx_draw_engine_set_texture_hook(rsx_texture_hook_wants_fn wants, rsx_texture_hook_replace_fn replace);
int  cellPad_host_controller_kind(void) __attribute__((weak));
}

namespace {
enum { BTN_CROSS, BTN_CIRCLE, BTN_SQUARE, BTN_TRIANGLE, BTN_N };
enum { MODE_PS, MODE_XBOX, MODE_KEYS };
const struct { uint64_t id; int btn; } kGlyph[] = {
    { 0xfdaf735dfa711d5eull, BTN_CROSS },
    { 0xe3b3a2e53f8da11aull, BTN_CIRCLE },
    { 0x5e3d4e452c1cd9f5ull, BTN_SQUARE },
    { 0x9155f5bbd7fab485ull, BTN_TRIANGLE },
};
const char* const kControl[BTN_N] = { "cross", "circle", "square", "triangle" };
const char        kXbox[BTN_N]    = { 'A', 'B', 'X', 'Y' };
const uint8_t     kXboxRGB[BTN_N][3] = { { 110, 200, 70 }, { 225, 60, 50 }, { 60, 140, 235 }, { 240, 200, 50 } };

/* 5x7 dot font, rows top to bottom, bit 4 = left. */
struct Ch { char c; uint8_t r[7]; };
const Ch kFont[] = {
    {'A',{0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}}, {'B',{0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}},
    {'C',{0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}}, {'D',{0x1E,0x11,0x11,0x11,0x11,0x11,0x1E}},
    {'E',{0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}}, {'F',{0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}},
    {'G',{0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}}, {'H',{0x11,0x11,0x11,0x1F,0x11,0x11,0x11}},
    {'I',{0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}}, {'J',{0x07,0x02,0x02,0x02,0x02,0x12,0x0C}},
    {'K',{0x11,0x12,0x14,0x18,0x14,0x12,0x11}}, {'L',{0x10,0x10,0x10,0x10,0x10,0x10,0x1F}},
    {'M',{0x11,0x1B,0x15,0x15,0x11,0x11,0x11}}, {'N',{0x11,0x19,0x15,0x13,0x11,0x11,0x11}},
    {'O',{0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}}, {'P',{0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}},
    {'Q',{0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}}, {'R',{0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}},
    {'S',{0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}}, {'T',{0x1F,0x04,0x04,0x04,0x04,0x04,0x04}},
    {'U',{0x11,0x11,0x11,0x11,0x11,0x11,0x0E}}, {'V',{0x11,0x11,0x11,0x11,0x11,0x0A,0x04}},
    {'W',{0x11,0x11,0x11,0x15,0x15,0x1B,0x11}}, {'X',{0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}},
    {'Y',{0x11,0x11,0x0A,0x04,0x04,0x04,0x04}}, {'Z',{0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}},
    {'0',{0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}}, {'1',{0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}},
    {'2',{0x0E,0x11,0x01,0x02,0x04,0x08,0x1F}}, {'3',{0x1E,0x01,0x01,0x0E,0x01,0x01,0x1E}},
    {'4',{0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}}, {'5',{0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}},
    {'6',{0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}}, {'7',{0x1F,0x01,0x02,0x04,0x08,0x08,0x08}},
    {'8',{0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}}, {'9',{0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}},
    {'<',{0x02,0x04,0x08,0x10,0x08,0x04,0x02}}, {'>',{0x08,0x04,0x02,0x01,0x02,0x04,0x08}},
    {'^',{0x04,0x0E,0x15,0x04,0x04,0x04,0x04}}, {'v',{0x04,0x04,0x04,0x04,0x15,0x0E,0x04}},
    {'?',{0x0E,0x11,0x01,0x02,0x04,0x00,0x04}},
};
const uint8_t* font_rows(char c)
{
    for (const Ch& g : kFont) if (g.c == c) return g.r;
    return kFont[sizeof kFont / sizeof kFont[0] - 1].r;
}

int  s_mode = -1;
char s_key[BTN_N][8];           /* the cap's text for each control, at most 3 characters */

/* The key bound to a control, as a cap can show it: one to three characters. */
void key_label(const char* name, char out[8])
{
    struct { const char* key; const char* cap; } kShort[] = {
        { "return", "RET" }, { "enter", "RET" }, { "space", "SPC" }, { "tab", "TAB" }, { "escape", "ESC" },
        { "up", "^" }, { "down", "v" }, { "left", "<" }, { "right", ">" }, { "shift", "SHF" },
        { "lshift", "SHF" }, { "rshift", "SHF" }, { "control", "CTL" }, { "lctrl", "CTL" }, { "backspace", "BSP" },
    };
    for (const auto& s : kShort) if (!strcasecmp(name, s.key)) { snprintf(out, 8, "%s", s.cap); return; }
    size_t n = strlen(name);
    if (n > 3) n = 3;
    for (size_t i = 0; i < n; i++) out[i] = (char)((name[i] >= 'a' && name[i] <= 'z') ? name[i] - 32 : name[i]);
    out[n] = 0;
}

/* [keyboard] of PS3_INPUT_MAP: `cross = "Z"`. A control with several keys shows the first. */
void load_keys(void)
{
    for (int b = 0; b < BTN_N; b++) snprintf(s_key[b], sizeof s_key[b], "?");
    const char* path = getenv("PS3_INPUT_MAP");
    FILE* f = path && *path ? fopen(path, "r") : nullptr;
    if (!f) return;
    char line[512];
    bool kb = false;
    while (fgets(line, sizeof line, f)) {
        char* p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '[') { kb = !strncasecmp(p, "[keyboard]", 10); continue; }
        if (!kb || *p == '#') continue;
        for (int b = 0; b < BTN_N; b++) {
            const size_t n = strlen(kControl[b]);
            if (strncasecmp(p, kControl[b], n) || (p[n] != ' ' && p[n] != '=' && p[n] != '\t')) continue;
            const char* q = strchr(p, '"');
            if (!q) break;
            char name[32]; size_t k = 0;
            for (q++; *q && *q != '"' && *q != ',' && k + 1 < sizeof name; q++) name[k++] = *q;
            name[k] = 0;
            if (k) key_label(name, s_key[b]);
        }
    }
    fclose(f);
}

int mode(void)
{
    if (s_mode >= 0) return s_mode;
    const char* e = getenv("AFRO_BUTTON_ICONS");
    if (e && !strcasecmp(e, "playstation")) s_mode = MODE_PS;
    else if (e && !strcasecmp(e, "xbox"))   s_mode = MODE_XBOX;
    else if (e && !strcasecmp(e, "keyboard")) s_mode = MODE_KEYS;
    else {
        const char* h = getenv("PS3RECOMP_METAL_HEADLESS");
        const int kind = cellPad_host_controller_kind ? cellPad_host_controller_kind() : 1;
#ifdef __ANDROID__
        /* No pad on Android is the on-screen pad (AfroActivity's TouchControls),
         * which draws the PlayStation symbols; there is no keyboard to name. */
        const int none = MODE_PS;
#else
        const int none = MODE_KEYS;
#endif
        s_mode = (h && h[0] == '1') ? MODE_PS : kind == 1 ? MODE_PS : kind == 2 ? MODE_XBOX : none;
    }
    if (s_mode == MODE_KEYS) load_keys();
    if (s_mode != MODE_PS)
        fprintf(stderr, "[afro] button prompts: %s%s\n", s_mode == MODE_XBOX ? "Xbox letters" : "keyboard keys",
                e && *e && strcasecmp(e, "auto") ? " (AFRO_BUTTON_ICONS)" : "");
    return s_mode;
}

/* The glyph for one button at n x n, RGBA, drawn at four samples a side. */
void draw(int btn, int md, int n, uint8_t* rgba)
{
    const int ss = 4, N = n * ss;
    const char* text = md == MODE_XBOX ? nullptr : s_key[btn];
    char one[2] = { kXbox[btn], 0 };
    if (md == MODE_XBOX) text = one;
    const int len = (int)strlen(text);
    /* the text's dot grid: 5 columns a character, one between */
    const int cols = len * 5 + (len - 1), rows = 7;
    const double box = md == MODE_XBOX ? 0.46 : (len == 1 ? 0.44 : 0.62);       /* of the glyph's side */
    const double dot = std::fmin(N * box / cols, N * 0.46 / rows);
    const double tx0 = (N - dot * cols) * 0.5, ty0 = (N - dot * rows) * 0.5;
    const uint8_t ink[3] = { md == MODE_XBOX ? kXboxRGB[btn][0] : (uint8_t)235,
                             md == MODE_XBOX ? kXboxRGB[btn][1] : (uint8_t)232,
                             md == MODE_XBOX ? kXboxRGB[btn][2] : (uint8_t)225 };
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) {
            double acc[4] = { 0, 0, 0, 0 };
            for (int sy = 0; sy < ss; sy++)
                for (int sx = 0; sx < ss; sx++) {
                    const double px = x * ss + sx + 0.5, py = y * ss + sy + 0.5;
                    const double u = px / N * 2.0 - 1.0, v = py / N * 2.0 - 1.0;
                    double r = 0, g = 0, b = 0, a = 0;
                    bool body;
                    double edge;         /* 0 inside .. 1 at the rim */
                    if (md == MODE_XBOX) {
                        const double d = std::sqrt(u * u + v * v);
                        body = d <= 0.92; edge = d / 0.92;
                    } else {
                        /* a key cap: a rounded square */
                        const double hw = 0.86, rad = 0.26;
                        const double qx = std::fabs(u) - (hw - rad), qy = std::fabs(v) - (hw - rad);
                        const double d = std::sqrt(std::fmax(qx, 0.0) * std::fmax(qx, 0.0) + std::fmax(qy, 0.0) * std::fmax(qy, 0.0)) +
                                         std::fmin(std::fmax(qx, qy), 0.0) - rad;
                        body = d <= 0.0; edge = 1.0 + d / hw;
                    }
                    if (body) {
                        /* dark, lighter towards the top, a pale rim */
                        const double shade = 44.0 + 26.0 * (1.0 - (v + 1.0) * 0.5);
                        const double rim = edge > 0.86 ? (edge - 0.86) / 0.14 : 0.0;
                        r = g = b = shade + rim * 70.0; a = 255.0;
                        const double gx = (px - tx0) / dot, gy = (py - ty0) / dot;
                        if (gx >= 0 && gy >= 0 && gx < cols && gy < rows) {
                            const int ci = (int)gx / 6, cx = (int)gx % 6, cy = (int)gy;
                            if (ci < len && cx < 5 && (font_rows(text[ci])[cy] >> (4 - cx)) & 1) { r = ink[0]; g = ink[1]; b = ink[2]; }
                        }
                    }
                    acc[0] += r * a; acc[1] += g * a; acc[2] += b * a; acc[3] += a;
                }
            uint8_t* o = rgba + (y * n + x) * 4;
            const double cover = acc[3] / (ss * ss);
            if (acc[3] > 0) { o[0] = (uint8_t)(acc[0] / acc[3] + 0.5); o[1] = (uint8_t)(acc[1] / acc[3] + 0.5); o[2] = (uint8_t)(acc[2] / acc[3] + 0.5); }
            else { o[0] = o[1] = o[2] = 0; }
            o[3] = (uint8_t)(cover + 0.5);
        }
}

/* One 4x4 block of RGBA as DXT5: alpha and colour each between the block's
 * two extremes, every pixel to its nearest step. Plain, and enough for flat
 * shapes. */
void encode_block(const uint8_t px[16][4], uint8_t out[16])
{
    int amin = 255, amax = 0, lo[3] = { 255, 255, 255 }, hi[3] = { 0, 0, 0 };
    for (int i = 0; i < 16; i++) {
        if (px[i][3] < amin) amin = px[i][3];
        if (px[i][3] > amax) amax = px[i][3];
        if (px[i][3] < 8) continue;                    /* an invisible pixel's colour does not count */
        for (int k = 0; k < 3; k++) { if (px[i][k] < lo[k]) lo[k] = px[i][k]; if (px[i][k] > hi[k]) hi[k] = px[i][k]; }
    }
    if (lo[0] > hi[0]) { for (int k = 0; k < 3; k++) lo[k] = hi[k] = 0; }
    out[0] = (uint8_t)amax; out[1] = (uint8_t)amin;
    uint64_t abits = 0;
    for (int i = 0; i < 16; i++) {
        int idx = 0;
        if (amax > amin) {
            /* a0 > a1: 8 steps, code 0 = a0, 1 = a1, 2..7 between */
            const int t = ((amax - px[i][3]) * 7 + (amax - amin) / 2) / (amax - amin);   /* 0 = max .. 7 = min */
            idx = t == 0 ? 0 : t == 7 ? 1 : t + 1;
        }
        abits |= (uint64_t)idx << (3 * i);
    }
    for (int k = 0; k < 6; k++) out[2 + k] = (uint8_t)(abits >> (8 * k));
    const auto to565 = [](const int c[3]) { return (uint16_t)(((c[0] >> 3) << 11) | ((c[1] >> 2) << 5) | (c[2] >> 3)); };
    uint16_t c0 = to565(hi), c1 = to565(lo);
    if (c0 < c1) { const uint16_t t = c0; c0 = c1; c1 = t; }
    out[8] = (uint8_t)c0; out[9] = (uint8_t)(c0 >> 8); out[10] = (uint8_t)c1; out[11] = (uint8_t)(c1 >> 8);
    const auto from565 = [](uint16_t c, int o[3]) { o[0] = ((c >> 11) & 31) * 255 / 31; o[1] = ((c >> 5) & 63) * 255 / 63; o[2] = (c & 31) * 255 / 31; };
    int pal[4][3];
    from565(c0, pal[0]); from565(c1, pal[1]);
    for (int k = 0; k < 3; k++) { pal[2][k] = (2 * pal[0][k] + pal[1][k]) / 3; pal[3][k] = (pal[0][k] + 2 * pal[1][k]) / 3; }
    uint32_t cbits = 0;
    for (int i = 0; i < 16; i++) {
        int best = 0, bd = 1 << 30;
        if (c0 != c1)
            for (int p = 0; p < 4; p++) {
                int d = 0;
                for (int k = 0; k < 3; k++) { const int e = px[i][k] - pal[p][k]; d += e * e; }
                if (d < bd) { bd = d; best = p; }
            }
        cbits |= (uint32_t)best << (2 * i);
    }
    for (int k = 0; k < 4; k++) out[12 + k] = (uint8_t)(cbits >> (8 * k));
}

int wants(uint32_t format, uint32_t w, uint32_t h, uint32_t levels)
{
    (void)levels;
    return (format & 0x9Fu) == 0x88u && w == 64 && h == 64;      /* COMPRESSED_DXT45 */
}

void replace(uint64_t id, uint32_t format, uint32_t level, uint32_t w, uint32_t h,
             uint8_t* data, uint32_t row_bytes, uint32_t rows)
{
    (void)format; (void)level;
    int btn = -1;
    for (const auto& g : kGlyph) if (g.id == id) btn = g.btn;
    if (btn < 0) return;
    const int md = mode();
    if (md == MODE_PS || w != h || w < 4 || w > 64 || row_bytes != w * 4u || rows != h / 4u) return;
    static uint8_t rgba[64 * 64 * 4];
    draw(btn, md, (int)w, rgba);
    for (uint32_t by = 0; by < h / 4u; by++)
        for (uint32_t bx = 0; bx < w / 4u; bx++) {
            uint8_t px[16][4];
            for (int j = 0; j < 4; j++)
                for (int i = 0; i < 4; i++) memcpy(px[j * 4 + i], rgba + ((by * 4 + j) * w + bx * 4 + i) * 4, 4);
            encode_block(px, data + by * row_bytes + bx * 16u);
        }
}
}  // namespace

void afro_glyphs_start(void)
{
    const char* e = getenv("AFRO_BUTTON_ICONS");
    if (e && !strcasecmp(e, "playstation")) return;
    rsx_draw_engine_set_texture_hook(wants, replace);
}
