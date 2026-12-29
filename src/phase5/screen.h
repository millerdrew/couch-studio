#pragma once
#include <stdio.h>
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>
#include "../common/canvas.h"
#include "../recorder/waves.h"

namespace studio {
enum Page { PAGE_TRACKS, PAGE_SONG, PAGE_AMP, PAGE_EFFECTS, PAGE_TAKES, PAGE_SETUP, PAGE_COUNT };
struct Ui {
    struct Row { std::string name, value, note; float bar; bool dim; };     // bar 0 to 1, or -1 for none
    struct Lane { std::string name, value; PeaksPtr peaks; int64_t frames = 0; bool used = false, mute = false, recording = false; };
    int page = 0, row = 0, first = 0;       // first: top visible row of a long list
    std::string input = "Guitar", take, timer, message, status, help[2], counters;
    std::string ask[2];                     // a question box when not empty
    std::vector<Row> rows;                  // every page but Tracks
    Lane lane[kTracks];
    std::string inputName, zoomName;
    int64_t viewFrom = 0, viewTo = 480000, playhead = 0;
    int light = 0;                          // 0 idle, 1 recording, 2 playing, 3 count-in or busy
    bool messageBad = false, statusOk = false, countersBad = false;
    float inDb = -96, outDb = -96;
    unsigned frame = 0;
};
static const int kVisibleRows = 9, kWaveX = 430, kWaveW = 1400, kLaneY = 318, kLaneH = 116;

inline void drawTimeline(Canvas& c, const Ui& s) {
    const uint32_t white = 0xF2F2F2, dim = 0x9AA7B8, bad = 0xFF5A4A, warm = 0xFFB454, panel = 0x2A3650, line = 0x33405A;
    static const uint32_t colour[] = {0x5BE38A, 0x5AB8FF, 0xE58CFF, 0xFFD45A};
    const double span = (double)std::max<int64_t>(1, s.viewTo - s.viewFrom);
    auto xOf = [&](int64_t f) { return kWaveX + (int)((f - s.viewFrom) / span * kWaveW); };
    // Time marks, at least 150 pixels apart
    static const int steps[] = {1, 2, 5, 10, 15, 30, 60, 120, 300, 600};
    int step = 600;
    for (int k : steps) if (k * 48000 / span * kWaveW >= 150) { step = k; break; }
    for (int64_t sec = (s.viewFrom / 48000 + step - 1) / step * step; sec * 48000 <= s.viewTo; sec += step) {
        int x = xOf(sec * 48000);
        char b[16];
        snprintf(b, sizeof b, "%d:%02d", (int)(sec / 60), (int)(sec % 60));
        if (x < kWaveX + kWaveW - 60) c.text(x + 6, 306, 28, dim, b);
        c.rect(x, 284, 2, kLaneY + kLaneH * kTracks - 284, line);
    }
    for (int k = 0; k < kTracks; k++) {
        const Ui::Lane& l = s.lane[k];
        const int y = kLaneY + k * kLaneH, mid = y + kLaneH / 2 - 3;
        const bool on = s.row == k;
        c.rect(90, y, kWaveX - 100, kLaneH - 6, on ? panel : 0x171E2B);
        if (on) c.rect(90, y, 8, kLaneH - 6, warm);
        c.text(112, y + 46, 36, on ? warm : l.used || l.recording ? white : dim, l.name);
        c.text(112, y + 92, 32, l.recording || l.mute ? bad : dim, l.value);
        c.rect(kWaveX, y, kWaveW, 2, line);
        if (!l.used && !l.recording) continue;
        const uint32_t col = l.recording ? bad : l.mute ? 0x4A556B : colour[k];
        int end = std::min(kWaveX + kWaveW, xOf(l.frames));
        if (end > kWaveX) c.rect(kWaveX, mid, end - kWaveX, 2, col);
        if (!l.peaks) continue;
        for (int x = kWaveX; x < end; x += 2) {
            int64_t a = s.viewFrom + (int64_t)((x - kWaveX) * span / kWaveW), b = s.viewFrom + (int64_t)((x + 2 - kWaveX) * span / kWaveW);
            int v = l.peaks->loudest(a, std::max(b, a + 1));
            if (!v) continue;
            int h = (int)(powf(v / 255.0f, 0.6f) * (kLaneH / 2 - 8));      // lifts quiet playing so it can be seen
            c.rect(x, mid - h, 2, h * 2 + 2, col);
        }
    }
    if (s.playhead >= s.viewFrom && s.playhead <= s.viewTo) {
        int x = std::min(xOf(s.playhead), kWaveX + kWaveW - 3);
        c.rect(x - 1, 280, 4, kLaneY + kLaneH * kTracks - 280, s.light == 1 ? bad : white);
        c.rect(x - 8, 276, 18, 10, s.light == 1 ? bad : white);
    }
    auto small = [&](int row, int x, int w, const char* k, const std::string& v) {
        bool on = s.row == row;
        c.rect(x, 790, w, 52, on ? panel : 0x171E2B);
        c.text(x + 20, 828, 36, on ? warm : dim, k);
        c.text(x + 160, 828, 36, white, on ? "<  " + v + "  >" : v);
    };
    small(4, 90, 850, "Input", s.inputName);
    small(5, 980, 850, "Zoom", s.zoomName);
}

inline void drawUi(Canvas& c, const Ui& s) {
    const uint32_t white = 0xF2F2F2, dim = 0x9AA7B8, good = 0x5BE38A, bad = 0xFF5A4A, warm = 0xFFB454, panel = 0x2A3650, line = 0x33405A;
    const uint32_t light = s.light == 1 ? bad : s.light == 2 ? good : s.light == 3 ? warm : line;
    c.clear(0x10151F);
    static const char* tabs[] = {"Tracks", "Song", "Amp", "Effects", "Takes", "Setup"};
    c.text(60, 72, 40, dim, "L1");
    c.text(1810, 72, 40, dim, "R1");
    for (int i = 0; i < PAGE_COUNT; i++) {
        c.rect(150 + i * 272, 20, 260, 72, i == s.page ? warm : panel);
        c.text(180 + i * 272, 71, 44, i == s.page ? 0x10151F : white, tabs[i]);
    }
    c.rect(0, 108, 1920, 10, light);
    c.text(100, 190, 60, white, s.take);
    c.text(1330, 200, 88, s.light ? light : white, s.timer);
    auto meter = [&](int x, const std::string& k, float db) {
        c.text(x, 252, 32, dim, k);
        c.rect(x + 120, 226, 700, 32, line);
        c.rect(x + 122, 228, 696, 28, 0x0A0D14);
        float f = db < -60 ? 0 : db > 0 ? 1 : (db + 60) / 60;
        c.rect(x + 122, 228, (int)(f * 696), 28, db > -0.5f ? bad : db > -12 ? warm : good);
    };
    meter(100, s.input, s.inDb);
    meter(980, "Output", s.outDb);
    if (s.page == PAGE_TRACKS) drawTimeline(c, s);
    else for (int i = s.first; i < (int)s.rows.size() && i < s.first + kVisibleRows; i++) {
        const auto& r = s.rows[i];
        int y = 278 + (i - s.first) * 62;
        bool on = i == s.row;
        if (on) c.rect(90, y, 1740, 58, panel);
        c.text(110, y + 43, 42, on ? warm : r.dim ? dim : white, r.name);
        if (r.bar >= 0) {
            c.rect(640, y + 22, 600, 14, line);
            c.rect(640, y + 22, (int)(r.bar * 600), 14, on ? warm : r.dim ? dim : good);
        }
        c.text(r.bar >= 0 ? 1290 : 640, y + 43, 42, r.dim ? dim : white, r.value);
        c.text(r.bar >= 0 ? 1540 : 1180, y + 42, 32, dim, r.note);
    }
    if (s.page != PAGE_TRACKS && s.first > 0) c.text(1840, 310, 36, warm, "^");
    if (s.page != PAGE_TRACKS && s.first + kVisibleRows < (int)s.rows.size()) c.text(1842, 825, 36, warm, "v");
    c.text(100, 888, 36, s.messageBad ? bad : white, s.message);
    c.text(100, 942, 36, warm, s.help[0]);
    c.text(100, 990, 36, warm, s.help[1]);
    c.text(100, 1042, 28, s.statusOk ? dim : bad, s.status);
    c.text(1200, 1042, 28, s.countersBad ? bad : dim, s.counters);
    if (!s.ask[0].empty()) {
        c.rect(250, 380, 1420, 300, bad);
        c.rect(258, 388, 1404, 284, 0x10151F);
        c.text(310, 490, 54, white, s.ask[0]);
        c.text(310, 610, 48, warm, s.ask[1]);
    }
    c.rect(1870, 130 + (s.frame / 30 % 2) * 26, 26, 26, good);
}
}  // namespace studio
