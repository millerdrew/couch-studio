#pragma once
#include <string>
#include <vector>
#include "../common/canvas.h"

enum Page { PAGE_RECORD, PAGE_AMP, PAGE_EFFECTS, PAGE_TAKES, PAGE_SETUP, PAGE_COUNT };
struct Ui {
    struct Row { std::string name, value, note; float bar; bool dim; };     // bar 0 to 1, or -1 for none
    int page = 0, row = 0, first = 0;       // first: top visible row of a long list
    std::string input = "Guitar", take, timer, message, status, help[2], counters;
    std::string ask[2];                     // a question box when not empty
    std::vector<Row> rows;
    int light = 0;                          // 0 idle, 1 recording, 2 playing, 3 count-in or busy
    bool messageBad = false, statusOk = false, countersBad = false;
    float inDb = -96, outDb = -96;
    unsigned frame = 0;
};
static const int kVisibleRows = 9;

inline void drawUi(Canvas& c, const Ui& s) {
    const uint32_t white = 0xF2F2F2, dim = 0x9AA7B8, good = 0x5BE38A, bad = 0xFF5A4A, warm = 0xFFB454, panel = 0x2A3650, line = 0x33405A;
    const uint32_t light = s.light == 1 ? bad : s.light == 2 ? good : s.light == 3 ? warm : line;
    c.clear(0x10151F);
    static const char* tabs[] = {"Record", "Amp", "Effects", "Takes", "Setup"};
    c.text(60, 72, 40, dim, "L1");
    c.text(1810, 72, 40, dim, "R1");
    for (int i = 0; i < PAGE_COUNT; i++) {
        c.rect(150 + i * 326, 20, 310, 72, i == s.page ? warm : panel);
        c.text(180 + i * 326, 71, 44, i == s.page ? 0x10151F : white, tabs[i]);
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
    for (int i = s.first; i < (int)s.rows.size() && i < s.first + kVisibleRows; i++) {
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
    if (s.first > 0) c.text(1840, 310, 36, warm, "^");
    if (s.first + kVisibleRows < (int)s.rows.size()) c.text(1842, 825, 36, warm, "v");
    c.text(100, 885, 38, s.messageBad ? bad : white, s.message);
    c.text(100, 942, 38, warm, s.help[0]);
    c.text(100, 992, 38, warm, s.help[1]);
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
