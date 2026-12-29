#include "canvas.h"
#include <stdio.h>
#include <map>
#include <algorithm>
#define STB_TRUETYPE_IMPLEMENTATION
#include "../../third_party/stb_truetype.h"

namespace {
struct Glyph { int w = 0, h = 0, ox = 0, oy = 0; float adv = 0; std::vector<uint8_t> a; };
std::vector<uint8_t> g_ttf;
stbtt_fontinfo g_font;
bool g_ok = false;
std::map<std::pair<int, int>, Glyph> g_cache;

const Glyph& glyph(int size, int cp) {
    auto key = std::make_pair(size, cp);
    auto it = g_cache.find(key);
    if (it != g_cache.end()) return it->second;
    Glyph g;
    float s = stbtt_ScaleForPixelHeight(&g_font, (float)size);
    int adv, lsb;
    stbtt_GetCodepointHMetrics(&g_font, cp, &adv, &lsb);
    g.adv = adv * s;
    unsigned char* b = stbtt_GetCodepointBitmap(&g_font, s, s, cp, &g.w, &g.h, &g.ox, &g.oy);
    if (b) { g.a.assign(b, b + g.w * g.h); stbtt_FreeBitmap(b, nullptr); }
    return g_cache[key] = g;
}
}

bool Canvas::loadFont(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    uint8_t buf[4096];
    size_t n;
    g_ttf.clear();
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) g_ttf.insert(g_ttf.end(), buf, buf + n);
    fclose(f);
    if (g_ttf.size() < 1024) return false;
    return g_ok = stbtt_InitFont(&g_font, g_ttf.data(), 0) != 0;
}

void Canvas::clear(uint32_t rgb) { std::fill(px.begin(), px.end(), 0xFF000000u | rgb); }

void Canvas::rect(int x, int y, int w, int h, uint32_t rgb) {
    int x1 = std::min(x + w, W), y1 = std::min(y + h, H);
    x = std::max(x, 0); y = std::max(y, 0);
    for (; y < y1; y++)
        for (int i = x; i < x1; i++) px[y * W + i] = 0xFF000000u | rgb;
}

int Canvas::text(int x, int y, int size, uint32_t rgb, const std::string& s) {
    if (!g_ok) return x;
    float pen = (float)x;
    for (unsigned char c : s) {
        const Glyph& g = glyph(size, c < 32 || c > 126 ? '?' : c);
        for (int j = 0; j < g.h; j++) {
            int py = y + g.oy + j;
            if (py < 0 || py >= H) continue;
            for (int i = 0; i < g.w; i++) {
                int qx = (int)pen + g.ox + i;
                if (qx < 0 || qx >= W) continue;
                uint32_t a = g.a[j * g.w + i], &d = px[py * W + qx], out = 0xFF000000u;
                for (int sh = 0; sh <= 16; sh += 8)
                    out |= ((((rgb >> sh) & 255) * a + ((d >> sh) & 255) * (255 - a)) / 255) << sh;
                d = out;
            }
        }
        pen += g.adv;
    }
    return (int)pen;
}
