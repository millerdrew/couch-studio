#pragma once
#include <stdio.h>
#include <string>
#include <vector>
#include "../common/canvas.h"

struct AmpState {
    struct Row { std::string name, value, hint; float bar; };   // bar 0 to 1, or -1 for none
    std::string status, record, detail, log;
    std::vector<Row> rows;
    int row = 0, preset = 0;
    bool ok = false, muted = false, recording = false, bypass = false, setup = false, gateOpen = false;
    float inDb = -96, outDb = -96, latency = 0, limitDb = 0;
    unsigned underruns = 0, late = 0, inputLost = 0, frame = 0;
};

inline void drawAmp(Canvas& c, const AmpState& s) {
    const uint32_t white = 0xF2F2F2, dim = 0x9AA7B8, good = 0x5BE38A, bad = 0xFF7A6B, warm = 0xFFB454, panel = 0x2A3650;
    c.clear(0x10151F);
    c.rect(0, 0, 1920, 12, s.recording ? bad : warm);
    c.text(100, 90, 60, white, "Couch Recorder");
    c.text(600, 90, 42, s.muted ? bad : s.ok ? good : warm, s.muted ? "MUTED" : s.status);
    auto meter = [&](int x, const char* k, float db) {
        c.text(x, 152, 34, dim, k);
        c.rect(x + 130, 122, 680, 40, 0x33405A);
        c.rect(x + 132, 124, 676, 36, 0x0A0D14);
        float f = db < -60 ? 0 : db > 0 ? 1 : (db + 60) / 60;
        c.rect(x + 132, 124, (int)(f * 676), 36, db > -0.5f ? bad : db > -12 ? warm : good);
    };
    meter(100, "Guitar", s.inDb);
    meter(1000, "Output", s.outDb);
    int y0 = 190;
    if (s.setup) c.text(104, 250, 48, warm, "Audio setup");
    else {
        static const char* names[] = {"Clean", "Crunch", "High gain"};
        for (int i = 0; i < 3; i++) {
            bool on = i == s.preset;
            c.rect(250 + i * 480, y0, 460, 80, on ? (s.bypass ? dim : warm) : panel);
            c.text(300 + i * 480, y0 + 57, 50, on ? 0x10151F : white, names[i]);
        }
        c.text(110, y0 + 55, 44, dim, "L1");
        c.text(1740, y0 + 55, 44, dim, "R1");
    }
    for (size_t i = 0; i < s.rows.size(); i++) {
        const auto& r = s.rows[i];
        int y = 292 + (int)i * 62;
        bool on = (int)i == s.row;
        if (on) c.rect(90, y, 1740, 58, panel);
        c.text(110, y + 43, 42, on ? warm : white, r.name);
        if (r.bar >= 0) {
            c.rect(520, y + 22, 800, 14, 0x33405A);
            c.rect(520, y + 22, (int)(r.bar * 800), 14, on ? warm : good);
        }
        int x = r.bar >= 0 ? 1370 : 520;
        c.text(x, y + 43, 42, white, on ? "<  " + r.value + "  >" : r.value);
        if (!r.hint.empty()) c.text(960, y + 42, 32, dim, r.hint);
        if (!s.setup && i == 0) c.text(1680, y + 42, 32, s.gateOpen ? good : dim, s.gateOpen ? "open" : "shut");
        if (!s.setup && i == 7 && s.limitDb < -0.5f) c.text(1680, y + 42, 32, warm, "limiting");
    }
    char b[200];
    snprintf(b, sizeof b, "Delay inside the PS4: about %.0f ms", s.ok ? s.latency : 0.0f);
    c.text(104, 902, 36, white, b);
    snprintf(b, sizeof b, "Underruns %u    Late blocks %u    Input gaps %u", s.underruns, s.late, s.inputLost);
    c.text(860, 902, 36, s.underruns + s.late + s.inputLost ? bad : good, b);
    c.text(104, 946, 32, s.recording ? bad : dim, s.setup ? s.detail : s.record);
    if (s.setup) {
        c.text(104, 600, 32, dim, s.log);
        c.text(104, 995, 34, white, "D-pad: change    SQUARE: zero counters    OPTIONS: back to the amp");
    } else {
        c.text(104, 995, 34, white, "D-pad: change    L1/R1: sound    CIRCLE: amp on/off    SQUARE: reset this sound");
        c.text(104, 1042, 34, white, "X: record 10 s    TRIANGLE: mute    OPTIONS: audio setup");
    }
    c.rect(1790, 40 + (s.frame / 30 % 2) * 30, 36, 36, good);
}
