// Runs on the PC: renders a phase's screen with sample data, and the PKG icon.
#include <stdlib.h>
#include "../src/phase0/screen.h"
#include "../src/phase1/screen.h"
#include "../src/phase2/screen.h"
#include "../src/phase3/screen.h"
#include "../src/phase4/screen.h"
#include "../src/phase5/screen.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "../third_party/stb_image_write.h"

static bool save(const Canvas& c, int w, int h, const char* path) {
    std::vector<uint8_t> rgb;
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++)
        for (int sh = 16; sh >= 0; sh -= 8) rgb.push_back(c.px[y * Canvas::W + x] >> sh);
    return stbi_write_png(path, w, h, 3, rgb.data(), w * 3) != 0;
}

int main(int argc, char** argv) {
    static Canvas c;
    if (argc != 5 || !c.loadFont(argv[2])) return 1;
    c.clear(0x10151F);
    c.rect(0, 0, 512, 24, 0xFFB454);
    const int bars[] = {60, 130, 220, 170, 260, 120, 190, 80};
    for (int i = 0; i < 8; i++) c.rect(64 + i * 50, 200 - bars[i] / 2 + 20, 34, bars[i], i == 4 ? 0xFFB454 : 0x5BE38A);
    c.text(64, 430, 84, 0xF2F2F2, "Couch");
    c.text(64, 488, 64, 0xFFB454, atoi(argv[1]) == 5 ? "Studio" : "Recorder");
    if (!save(c, 512, 512, argv[3])) return 1;
    if (atoi(argv[1]) == 1) {
        ProofState p;
        p.cable = "yes (12ba:00ff)"; p.cableOk = true;
        p.route = "A: system audio"; p.status = "Capturing: Open type 1, 48000 Hz, 256 frames, mono"; p.statusOk = true;
        p.levelDb = -18; p.holdDb = -9; p.rate = "47998 Hz measured"; p.identity = "UNPLUG the cable now to check it is the source";
        p.record = "Recording 4 of 10 seconds"; p.recording = true;
        for (int i = 0; i < 7; i++) p.recent.push_back("PREVIEW ONLY  Open user 268435456 type 1 48000 Hz len 256 fmt 0 = 0x30010000");
        drawProof(c, p);
        return save(c, Canvas::W, Canvas::H, argv[4]) ? 0 : 1;
    }
    if (atoi(argv[1]) == 2) {
        MonitorState m;
        m.status = "LIVE: play your guitar"; m.ok = true; m.inDb = -18; m.outDb = -10; m.latency = 21; m.row = 1; m.late = 3;
        const char* t[5][3] = {{"Volume", "+6 dB", "only changes this app"}, {"Safety buffer", "5.3 ms", "raise if Underruns climbs"},
            {"Output block", "5.3 ms", "raise if Late blocks climbs"}, {"USB block", "4 ms", "raise if Input gaps climbs"},
            {"Output mode", "Fastest", "Fast or Safe if it crackles with no counts"}};
        for (int i = 0; i < 5; i++) { m.names[i] = t[i][0]; m.values[i] = t[i][1]; m.hints[i] = t[i][2]; }
        m.detail = "PREVIEW ONLY  in 48000 Hz   out 48000 Hz   buffered 7.3 ms   clock drift +12 ppm   clipped 0";
        m.record = "Saved both recordings in /data/couch-recorder/recordings"; m.log = "log: /data/couch-recorder/logs/phase2-20261228-040000.log";
        drawMonitor(c, m);
        return save(c, Canvas::W, Canvas::H, argv[4]) ? 0 : 1;
    }
    if (atoi(argv[1]) == 3) {
        AmpState m;
        m.status = "LIVE"; m.ok = true; m.inDb = -18; m.outDb = -8; m.latency = 11.1f; m.row = 2; m.preset = 1; m.gateOpen = true;
        m.rows = {{"Noise gate", "-64 dB", "", 0.32f}, {"Input gain", "+0 dB", "", 0.33f}, {"Drive", "5.0", "", 0.5f}, {"Bass", "+0 dB", "", 0.5f},
                  {"Mid", "+2 dB", "", 0.58f}, {"Treble", "+1 dB", "", 0.54f}, {"Reverb", "2.0", "", 0.2f}, {"Level", "+0 dB", "", 0.71f},
                  {"Cab", "Open 1x12", "", -1}};
        m.detail = "PREVIEW ONLY  in 48000 Hz   out 48000 Hz   buffered 1.8 ms   clock drift +12 ppm   clipped 0";
        m.record = "X records 10 seconds, dry and through the amp";
        drawAmp(c, m);
        return save(c, Canvas::W, Canvas::H, argv[4]) ? 0 : 1;
    }
    if (atoi(argv[1]) == 4) {           // three pages: screen-preview.png, -2 and -3
        Ui u;
        u.take = "Take 012"; u.timer = "0:14.3"; u.light = 1; u.inDb = -17; u.outDb = -8; u.statusOk = true;
        u.status = "PREVIEW ONLY  Live. Delay inside the PS4 about 12 ms"; u.counters = "Underruns 0  Late 0  Gaps 0  Disk 0";
        u.message = "Recording Take 012, track 3"; u.help[0] = "SQUARE: stop    X: stop    TOUCHPAD: mute all";
        u.help[1] = "TRIANGLE: mute track    CIRCLE: delete track"; u.row = 1;
        u.rows = {{"Track 1  Clean", "+0 dB", "1:24", 0.87f, false}, {"Track 2  High gain", "-6 dB", "1:22", 0.74f, false}, {"Track 3", "recording", "", -1, false},
                  {"Track 4", "empty", "", -1, true}, {"Tempo", "100 BPM", "fixed for this take", -1, true}, {"Metronome", "Count-in only", "", -1, false},
                  {"Count-in", "1 bar", "", -1, false}, {"Beats per bar", "4", "", -1, true}, {"Metronome volume", "-6 dB", "", 0.67f, false}};
        drawUi(c, u);
        std::string out = argv[4], stem = out.substr(0, out.size() - 4);
        if (!save(c, Canvas::W, Canvas::H, argv[4])) return 1;
        u.page = PAGE_EFFECTS; u.light = 0; u.timer = "1:24"; u.row = 3; u.message = "Saved Take 012, track 3 (1:22)";
        u.help[0] = "SQUARE: record track 4    X: play    OPTIONS: new take    TOUCHPAD: mute all"; u.help[1] = "TRIANGLE: amp on/off    CIRCLE: reset this sound";
        u.rows = {{"Sound", "Clean", "", -1, false}, {"Reverb", "3.0", "", 0.3f, false}, {"Delay", "4.0", "", 0.4f, false}, {"Delay time", "380 ms", "", 0.29f, false},
                  {"Delay repeats", "3.0", "", 0.3f, false}, {"Tremolo", "0.0", "", 0, false}, {"Tremolo speed", "5.0 Hz", "", 0.36f, false}};
        drawUi(c, u);
        if (!save(c, Canvas::W, Canvas::H, (stem + "-2.png").c_str())) return 1;
        u.page = PAGE_TAKES; u.row = 0; u.help[1] = "CIRCLE: export    TRIANGLE: delete take"; u.rows.clear();
        for (int i = 12; i > 0; i--) { char n[16]; snprintf(n, sizeof n, "Take %03d", i); u.rows.push_back({n, "1:24", "3 tracks", -1, i != 12}); }
        u.ask[0] = "Delete Take 012 and its 3 tracks?"; u.ask[1] = "X: delete for good        CIRCLE: keep";
        drawUi(c, u);
        return save(c, Canvas::W, Canvas::H, (stem + "-3.png").c_str()) ? 0 : 1;
    }
    if (atoi(argv[1]) == 5) {
        studio::Ui u;
        u.take = "Take 012"; u.timer = "0:35.2"; u.light = 1; u.inDb = -17; u.outDb = -8; u.statusOk = true; u.row = 1;
        u.status = "PREVIEW ONLY  Live. Delay inside the PS4 about 12 ms"; u.counters = "Underruns 0  Late 0  Gaps 0  Disk 0";
        u.message = "Recording Take 012, track 3 from 0:20"; u.help[0] = "SQUARE: stop    X: stop"; u.help[1] = "LEFT/RIGHT: volume    TRIANGLE: mute track    CIRCLE: delete track";
        u.inputName = "Microphone"; u.zoomName = "Whole take"; u.input = "Mic"; u.viewTo = 84 * 48000; u.playhead = 35 * 48000;
        const char* names[] = {"1  Clean", "2  High gain", "Track 3", "Track 4"}; const char* vals[] = {"+0 dB", "MUTED", "recording", "empty"};
        for (int k = 0; k < 4; k++) {
            auto& l = u.lane[k]; l.name = names[k]; l.value = vals[k]; l.used = k < 2; l.mute = k == 1; l.recording = k == 2; l.frames = (k == 2 ? 35 : 84 - k * 6) * 48000ll;
            if (k == 3) continue;
            l.peaks = std::make_shared<Peaks>((size_t)(l.frames / Peaks::kStep));
            for (size_t i = 0; i < l.peaks->v.size(); i++) l.peaks->v[i] = k == 2 && i < 1000 ? 0 : (uint8_t)(150 * exp(-(double)(i % (37 + k * 20)) / (14 + k * 9)) + rand() % 20);
            l.peaks->ready = (int)l.peaks->v.size();
        }
        drawUi(c, u);
        return save(c, Canvas::W, Canvas::H, argv[4]) ? 0 : 1;
    }
    HelloState s;
    s.system = "firmware  9.030.001 (rc 0x0)   PS4 Pro: yes";
    s.logPath = "/data/couch-recorder/logs/phase0-20261227-180000.log";
    s.pad = "OK: connected"; s.padOk = true; s.presses = 3;
    s.audioIn = "OK: loaded, 5 of 5 functions found";
    s.usbd = "FAILED to load, 0x80020002";
    for (int i = 0; i < 12; i++) s.recent.push_back("PREVIEW ONLY  load /system/common/lib/libSceUsbd.sprx = 0x80020002");
    drawHello(c, s);
    return save(c, Canvas::W, Canvas::H, argv[4]) ? 0 : 1;
}
