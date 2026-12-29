#pragma once
#include <stdio.h>
#include <deque>
#include <string>
#include "../common/canvas.h"

struct ProofState {
    std::string cable, route, status, rate, identity, record;
    bool cableOk = false, statusOk = false, recording = false;
    int identityState = 0;   // 0 pending, 1 verified, 2 wrong
    float levelDb = -96, holdDb = -96;
    unsigned frame = 0;
    std::deque<std::string> recent;
};

inline void drawProof(Canvas& c, const ProofState& s) {
    const uint32_t white = 0xF2F2F2, dim = 0x9AA7B8, good = 0x5BE38A, bad = 0xFF7A6B, warm = 0xFFB454;
    c.clear(0x10151F);
    c.rect(0, 0, 1920, 12, s.recording ? bad : warm);
    int x = c.text(100, 110, 76, white, "Couch Recorder");
    c.text(x + 40, 110, 44, warm, "Phase 1: input proof");
    auto row = [&](int y, const char* k, const std::string& v, uint32_t col) {
        c.text(104, y, 40, dim, k);
        c.text(380, y, 40, col, v);
    };
    row(190, "Cable on USB", s.cable, s.cableOk ? good : bad);
    row(245, "Route", s.route, white);
    row(300, "Status", s.status, s.statusOk ? good : warm);
    row(355, "Arrival rate", s.rate, white);
    row(410, "Source check", s.identity, s.identityState == 1 ? good : s.identityState == 2 ? bad : warm);
    auto px = [](float db) { db = db < -72 ? -72 : db > 0 ? 0 : db; return (int)((db + 72) / 72 * 1716); };
    c.rect(100, 445, 1720, 90, 0x33405A);
    c.rect(102, 447, 1716, 86, 0x0A0D14);
    int w = px(s.levelDb), amber = px(-12), red = px(-3);
    c.rect(102, 447, w < amber ? w : amber, 86, good);
    if (w > amber) c.rect(102 + amber, 447, (w < red ? w : red) - amber, 86, warm);
    if (w > red) c.rect(102 + red, 447, w - red, 86, bad);
    if (s.holdDb > -72) c.rect(100 + px(s.holdDb), 447, 5, 86, white);
    char b[64];
    if (s.holdDb <= -96) snprintf(b, sizeof b, "Level: digital silence");
    else snprintf(b, sizeof b, "Level: peak %.0f dBFS%s", s.holdDb, s.holdDb > -0.5f ? "  CLIPPING" : "");
    c.text(104, 585, 40, white, b);
    row(645, "Recording", s.record, s.recording ? bad : white);
    c.rect(100, 670, 1720, 3, 0x33405A);
    int y = 710;
    size_t n = s.recent.size(), first = n > 8 ? n - 8 : 0;
    for (size_t i = first; i < n; i++, y += 35) c.text(104, y, 28, dim, s.recent[i].substr(0, 120));
    c.text(104, 1035, 40, white, "X: record 10 s    TRIANGLE: scan route A    CIRCLE: route B    PS: exit");
    c.rect(1780, 40 + (s.frame / 30 % 2) * 30, 40, 40, good);
}
