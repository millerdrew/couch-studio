#pragma once
#include <deque>
#include <string>
#include "../common/canvas.h"

struct HelloState {
    std::string system, logPath, logError, pad;
    std::string audioIn = "not checked", usbd = "not checked";
    int presses = 0;
    bool padOk = false;
    unsigned frame = 0;
    std::deque<std::string> recent;
};

inline void drawHello(Canvas& c, const HelloState& s) {
    const uint32_t white = 0xF2F2F2, dim = 0x9AA7B8, good = 0x5BE38A, bad = 0xFF7A6B, warm = 0xFFB454;
    c.clear(0x10151F);
    c.rect(0, 0, 1920, 12, warm);
    c.text(100, 150, 110, white, "Couch Recorder");
    c.text(104, 215, 48, warm, "Phase 0: hello world");
    auto row = [&](int y, const char* k, const std::string& v, uint32_t col) {
        c.text(104, y, 42, dim, k);
        c.text(420, y, 42, col, v);
    };
    auto status = [&](const std::string& v) { return v[0] == 'n' ? dim : v.compare(0, 2, "OK") ? bad : good; };
    row(310, "System", s.system, white);
    row(370, "Log file", s.logPath.empty() ? "FAILED  " + s.logError : s.logPath, s.logPath.empty() ? bad : good);
    row(430, "Controller", s.pad, s.padOk ? good : bad);
    row(490, "X presses", std::to_string(s.presses), white);
    row(550, "AudioIn", s.audioIn, status(s.audioIn));
    row(610, "USB library", s.usbd, status(s.usbd));
    c.rect(100, 645, 1720, 3, 0x33405A);
    int y = 690;
    size_t n = s.recent.size(), first = n > 8 ? n - 8 : 0;
    for (size_t i = first; i < n; i++, y += 36) c.text(104, y, 30, dim, s.recent[i].substr(0, 110));
    c.text(104, 1030, 44, white, "X: count a press     SQUARE: check input libraries     PS: exit");
    c.rect(1780, 80 + (s.frame / 30 % 2) * 30, 40, 40, good);  // moves while the app is alive
}
