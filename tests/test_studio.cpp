// Usage: test_studio <empty folder>. PC test with a simulated cable and output; proves app logic, not PS4 behaviour.
#include <stdio.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <signal.h>
#include <algorithm>
#include <functional>
#include <vector>
#include "../src/common/log.h"
#include "../src/common/monitor.h"
#include "../src/phase5/app.h"
#include "fake_usb.h"
using namespace studio;

static Amp g_amp;
static Session g_s(g_amp);
static std::string base;
static std::vector<int16_t> samples(const std::string& p, int* ch = nullptr) {
    WavIn w; std::vector<int16_t> v; if (!w.open(p)) return v;
    v.resize(w.frames * w.ch); assert(w.read(0, v.data(), (int)w.frames) == w.frames); if (ch) *ch = w.ch; return v;
}
static bool exists(const std::string& p) { struct stat s; return stat(p.c_str(), &s) == 0; }

// ---------- app: real time, buttons only ----------
static int frames; static int64_t slotFree;
static int32_t oOpen(uint32_t n) { frames = n; slotFree = 0; return 0x20000001; }
static int32_t oOut(int32_t, const void* p) {
    int64_t now = Capture::nowUs(); if (slotFree > now) usleep(slotFree - now);
    if (p) { now = Capture::nowUs(); int64_t len = frames * 1000000LL / 48000; slotFree = std::max(slotFree + len, now - len); }
    return frames;
}
static int32_t oClose(int32_t) { return 0; }
static App* app;
static void run(double sec, uint32_t held = 0) { for (int i = 0; i < sec * 60; i++) { app->tick(0, held, Capture::nowUs()); usleep(16000); } }
static void press(uint32_t b) { app->tick(b, b, Capture::nowUs()); usleep(16000); app->tick(0, 0, Capture::nowUs()); usleep(16000); }
static void until(std::function<bool()> f, const char* what, int sec = 10) { for (int i = 0; i < sec * 60; i++) { if (f()) return; run(0.017); } printf("TIMEOUT %s; message: %s\n", what, app->ui.message.c_str()); exit(1); }
static void page(int p) { while (app->ui.page != p) press(B_R1); }
static void row(int r) { while (app->ui.row != r) press(B_DOWN); }
static bool says(const char* s) { return app->ui.message.find(s) != std::string::npos; }

static void appTest() {
    g_cap.usb = {uInit, uList, uFree, uDesc, uOpen, uClose, uClaim, uOk2, uOk2, uDetach, uAttach, uAlt, uCtl, uAlloc, uFreeT, uFill, uLens, uSubmit, uCancel, uEvents};
    g_cap.usbOk = true;
    g_cap.ain = {mOpen, mHq, mInput, aClose, aSilent}; g_cap.ainOk = true;
    g_mon.out = {oOpen, oOut, oClose}; g_mon.effectMs = Amp::latencyMs();
    g_mon.effect = [](const float* in, float* l, float* r, int n) { g_s.process(in, l, r, n); };
    g_cap.sink = [](const int16_t* p, int n, int c) { g_mon.push(p, n, c); };
    g_log.base = base; g_s.startThread(); g_cap.start();
    mkdir((base + "/takes").c_str(), 0777); mkdir((base + "/takes/Take 007").c_str(), 0777); mkdir((base + "/takes/not a take").c_str(), 0777);   // names go on after the highest
    app = new App(g_amp, g_s); app->start(base);
    until([] { return g_cap.good() && g_mon.flowing; }, "live");
    page(PAGE_SONG); row(1); press(B_LEFT); assert(app->ui.rows[1].value == "Off"); page(PAGE_TRACKS);
    const int64_t s5 = 5 * 48000;
    press(B_OPTIONS); press(B_SQUARE); run(3); assert(app->ui.light == 1 && app->ui.lane[0].recording && app->ui.lane[0].peaks->ready > 50 && app->ui.lane[0].peaks->loudest(0, 96000) > 0);
    press(B_R2); assert(says("Stop first")); run(4.5); press(B_SQUARE); until([] { return says("Saved Take 008, track 1"); }, "first take");
    const Take& k = app->all()[1]; int64_t len = k.track[0].frames; assert(app->head() == 0 && len > 7 * 48000 && app->ui.lane[0].peaks && app->ui.lane[0].peaks->loudest(0, len) == Peaks::scale(app->ui.lane[0].peaks->loudest(0, len) << 7));
    press(B_R2); assert(app->head() == s5 && app->ui.playhead == s5); press(B_R2); assert(app->head() == len); press(B_L2); assert(app->head() == len - s5); press(B_L3); assert(app->head() == 0); press(B_L2); assert(app->head() == 0);
    puts("  record, waveform, skipping while stopped: ok");
    press(B_CROSS); run(1); assert(app->ui.light == 2); press(B_R2); run(0.5); assert(app->ui.light == 2 && app->ui.playhead > s5 + 48000 && app->ui.playhead < s5 + 100000);
    press(B_L2); run(0.3); assert(app->ui.light == 2 && app->ui.playhead < 48000 * 2);
    press(B_R2); press(B_L2); press(B_R2); run(0.4); assert(app->ui.light == 2 && app->ui.playhead > s5);                         // quick taps add up
    press(B_L3); run(0.2); assert(app->ui.light == 2 && app->ui.playhead < 48000); press(B_R2); run(0.3);
    press(B_CROSS); until([] { return g_s.idle(); }, "pause"); run(0.1); int64_t held = app->head(); assert(held > s5 && held < len); run(0.3); assert(app->head() == held);
    press(B_CROSS); run(0.3); assert(app->ui.playhead > held && app->ui.light == 2); until([] { return g_s.idle(); }, "end"); run(0.1); assert(app->head() == 0);   // plays on from the pause, rewinds at the end
    press(B_CROSS); run(0.3); press(B_R2); press(B_R2); run(0.4); assert(g_s.idle() && app->head() == len);
    puts("  play, skip while playing, pause, end: ok");
    press(B_L3); press(B_R2); assert(app->ui.help[0].find("record track 2 from 0:05") != std::string::npos); press(B_SQUARE); run(1.5); assert(app->ui.lane[1].recording); press(B_SQUARE); until([] { return says("Saved Take 008, track 2"); }, "punch in");
    assert(app->head() == s5 && k.track[1].frames > s5 + 48000 && k.track[1].frames < s5 + 2 * 48000);
    { auto v = samples(base + "/takes/Take 008/track2-dry.wav"); int a = 0, b = 0; for (int i = 0; i < (int)v.size(); i++) (i < s5 ? a : b) = std::max(i < s5 ? a : b, abs((int)v[i])); assert(a == 0 && b > 7000); }
    row(5); press(B_RIGHT); press(B_RIGHT); press(B_RIGHT); assert(app->ui.zoomName == "10 seconds" && app->ui.viewTo - app->ui.viewFrom == 480000); press(B_LEFT);
    row(1); press(B_LEFT); assert(app->ui.lane[1].value == "-1 dB"); press(B_TRIANGLE); assert(app->ui.lane[1].mute); press(B_CIRCLE); assert(!app->ui.ask[0].empty()); press(B_CROSS); assert(!k.track[1].used && k.track[0].used && !app->ui.lane[1].used);
    puts("  record from the playhead, zoom, volume, mute, delete: ok");
    auto vocals = [](const char* what) {   // a clean 440 Hz tone, whichever way the PS4 delivers it
        until([] { return g_cap.good() && g_mon.flowing && g_cap.measuredRate() > 46500; }, what); run(0.5);
        press(B_OPTIONS); press(B_SQUARE); run(2); press(B_SQUARE); until([] { return says("Saved"); }, "vocal take");
        auto v = samples(app->all().back().dir + "/track1-dry.wav"); int jump = 0, rises = 0; for (size_t i = 1000; i < v.size(); i++) { jump = std::max(jump, abs(v[i] - v[i - 1])); rises += v[i - 1] < 0 && v[i] >= 0; }
        double hz = rises * 48000.0 / (v.size() - 1000); printf("  %s: %.1f Hz, biggest step %d\n", what, hz, jump); assert(jump < 520 && fabs(hz - 440) < 3);
        page(PAGE_TAKES); row(1); row(0); press(B_TRIANGLE); press(B_CROSS); page(PAGE_TAKES); row(1); row(0); page(PAGE_TRACKS);
    };
row(4); press(B_RIGHT); until([] { return micPort == 0 && g_cap.good(); }, "mic, past a silent port", 15); run(1); vocals("microphone at 16 kHz");
    assert(app->ui.inputName == "Microphone" && app->ui.input == "Mic" && g_mon.inputBlock == 768 && g_s.hearLive);
    micPlugged = false; until([] { return says("Switched to the guitar cable"); }, "mic unplugged, guitar takes over"); until([] { return g_cap.good() && g_mon.flowing; }, "guitar live"); assert(app->ui.inputName == "Guitar cable" && g_mon.inputBlock < 400);
    micPlugged = true; plugged = false; until([] { return says("Switched to the microphone"); }, "guitar unplugged, mic takes over", 15); until([] { return g_cap.good() && g_mon.flowing; }, "mic live");
    plugged = true; run(1.5); assert(app->ui.input == "Mic"); press(B_R3); until([] { return !g_cap.good(); }, "off"); until([] { return g_cap.good() && app->ui.input == "Guitar"; }, "R3 to guitar");
    micPlugged = plugged = false; until([] { return !g_cap.good(); }, "both gone"); run(2); press(B_SQUARE); assert(says("Guitar cable is not running")); micPlugged = plugged = true; until([] { return g_cap.good(); }, "back");
    puts("  unplugging, plugging and R3 switch inputs: ok");
    press(B_R3); until([] { return !g_cap.good(); }, "off"); until([] { return g_cap.good() && g_mon.flowing; }, "mic"); row(4); press(B_LEFT); until([] { return !g_cap.good(); }, "off"); until([] { return g_cap.good() && g_mon.flowing; }, "guitar");
    lostMs = 2; run(3); assert(app->ui.status.find("% of the sound is arriving") != std::string::npos); puts(("  " + app->ui.status).c_str()); lostMs = 0;
    run(1.8); assert(exists(base + "/studio.txt") && !exists(base + "/settings.txt"));                                              // leaves the recorder's settings alone
    { FILE* f = fopen((base + "/settings.txt").c_str(), "w"); fputs("bpm=133\nlistenMs=7\ninput=1\nblock=2\nsafety=5\ns3.Input gain=6\n", f); fclose(f); unlink((base + "/studio.txt").c_str()); }
    micPlugged = false; run(1);
    App* again = new App(g_amp, g_s); again->start(base); std::swap(app, again); run(0.3); page(PAGE_SONG); assert(app->ui.rows[0].value == "133 BPM" && app->listenMs() == 0 && g_mon.block == 256); until([] { return says("Switched to the guitar cable"); }, "started on the mic with only the cable"); micPlugged = true; until([] { return g_cap.good() && g_mon.flowing; }, "guitar after start"); assert(app->listenMs() == 7);
    page(PAGE_TAKES); row(1); row(0); page(PAGE_TRACKS); run(0.5); assert(app->ui.lane[0].peaks && app->ui.lane[0].peaks->ready == (int)app->ui.lane[0].peaks->v.size() && app->ui.lane[0].peaks->loudest(0, len) > 0);   // read back from disk
    puts("  microphone, settings, waveform from disk: ok");
    // Play on a take whose only track was deleted, after a count-in left the clock below zero.
    press(B_OPTIONS); page(PAGE_SONG); row(1); if (app->ui.rows[1].value == "Off") press(B_RIGHT); press(B_SQUARE); run(0.5); press(B_SQUARE); until([] { return says("Nothing recorded"); }, "count-in");
    page(PAGE_TAKES); row(1); row(0); page(PAGE_TRACKS); row(0); press(B_CIRCLE); press(B_CROSS); press(B_CROSS); run(0.3); printf("  empty take: %s, playhead %lld\n", app->ui.message.c_str(), (long long)app->head()); assert(app->head() == 0);
    srand(9); for (int i = 0; i < 1000; i++) { static const uint32_t all[] = {B_OPTIONS, B_UP, B_RIGHT, B_DOWN, B_LEFT, B_L1, B_R1, B_TRIANGLE, B_CIRCLE, B_CROSS, B_SQUARE, B_TOUCH, B_L2, B_R2, B_R2, B_L3, B_CROSS}; uint32_t b = all[rand() % 17]; app->tick(b, b, Capture::nowUs()); usleep(8000); assert(app->ui.row >= 0 && app->head() >= 0 && app->ui.viewTo > app->ui.viewFrom); }
    until([] { if (!g_s.idle()) press(B_CROSS); return g_s.idle(); }, "random buttons");
    puts("  1000 random buttons: ok");
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    assert(argc == 3); base = argv[2]; appTest();
    puts("PASSED"); fflush(stdout); _exit(0);
}
