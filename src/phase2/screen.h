#pragma once
#include <stdio.h>
#include <string>
#include "../common/canvas.h"

struct MonitorState {
    std::string status, record;
    bool ok = false, muted = false, recording = false;
    float inDb = -96, outDb = -96, latency = 0, buffered = 0;
    unsigned underruns = 0, late = 0, inputLost = 0;
    int row = 0;
    std::string names[5], values[5], hints[5];
    std::string detail, log;
    unsigned frame = 0;
};

inline void drawMonitor(Canvas& c, const MonitorState& s) {
    const uint32_t white = 0xF2F2F2, dim = 0x9AA7B8, good = 0x5BE38A, bad = 0xFF7A6B, warm = 0xFFB454;
    c.clear(0x10151F);
    c.rect(0, 0, 1920, 12, s.recording ? bad : warm);
    int x = c.text(100, 105, 72, white, "Couch Recorder");
    c.text(x + 40, 105, 42, warm, "Phase 2: live monitoring");
    c.text(104, 165, 40, s.ok ? good : warm, s.status);
    auto meter = [&](int y, const char* k, float db) {
        c.text(104, y + 40, 38, dim, k);
        c.rect(260, y, 1560, 50, 0x33405A);
        c.rect(262, y + 2, 1556, 46, 0x0A0D14);
        float f = db < -60 ? 0 : db > 0 ? 1 : (db + 60) / 60;
        c.rect(262, y + 2, (int)(f * 1556), 46, db > -1 ? bad : db > -12 ? warm : good);
    };
    meter(195, "Guitar", s.inDb);
    meter(260, "Output", s.outDb);
    if (s.muted) c.text(280, 300, 38, bad, "MUTED");

    char b[160];
    snprintf(b, sizeof b, "%.0f ms", s.latency);
    c.text(104, 410, 34, dim, "Estimated delay inside the PS4");
    c.text(104, 490, 84, white, s.ok ? b : "-");
    auto count = [&](int px, const char* k, unsigned v) {
        c.text(px, 410, 34, dim, k);
        c.text(px, 490, 84, v ? bad : good, std::to_string(v));
    };
    count(760, "Underruns", s.underruns);
    count(1100, "Late blocks", s.late);
    count(1440, "Input gaps", s.inputLost);

    for (int i = 0; i < 5; i++) {
        int y = 525 + i * 68;
        if (i == s.row) c.rect(90, y, 1740, 62, 0x2A3650);
        c.text(110, y + 45, 42, i == s.row ? warm : white, s.names[i]);
        c.text(560, y + 45, 42, white, (i == s.row ? "<  " : "    ") + s.values[i] + (i == s.row ? "  >" : ""));
        c.text(960, y + 43, 32, dim, s.hints[i]);
    }
    c.text(104, 912, 32, dim, s.detail);
    c.text(104, 952, 32, s.recording ? bad : dim, s.record);
    c.text(104, 990, 26, dim, s.log);
    c.text(104, 1045, 38, white, "D-pad: change    X: record 10 s    TRIANGLE: mute    SQUARE: zero counters");
    c.rect(1780, 40 + (s.frame / 30 % 2) * 30, 40, 40, good);
}
