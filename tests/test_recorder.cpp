// Usage: test_recorder <engine|app> <empty folder>. PC test with a simulated cable and output; proves app logic, not PS4 behaviour.
#include <stdio.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <signal.h>
#include <algorithm>
#include <functional>
#include <vector>
#include "../src/common/log.h"
#include "../src/common/monitor.h"
#include "../src/phase4/app.h"
#include "fake_usb.h"

static Amp g_amp;
static Session g_s(g_amp);
static std::string base;
static std::vector<int16_t> samples(const std::string& p, int* ch = nullptr) {
    WavIn w; std::vector<int16_t> v; if (!w.open(p)) return v;
    v.resize(w.frames * w.ch); assert(w.read(0, v.data(), (int)w.frames) == w.frames); if (ch) *ch = w.ch; return v;
}
static bool exists(const std::string& p) { struct stat s; return stat(p.c_str(), &s) == 0; }

// ---------- engine: virtual time, with a player whose sound comes back `loop` samples after the app made it ----------
static std::vector<float> line(48000);
static int64_t clockPos;
typedef std::function<float(int64_t, float)> Player;       // (samples since start, what is heard) -> what is played
static bool runJob(const Session::Job& j, int loop, int64_t frames, Player play, std::string* text, std::vector<float>* heard = nullptr, bool pace = true) {
    assert(g_s.begin(j) && !g_s.begin(j));
    float in[256], l[256], r[256];
    int64_t started = -1; bool stopped = false; bool ok = false;
    std::fill(line.begin(), line.end(), 0.0f);
    for (int64_t n = 0;; n++) {
        assert(n < 2000000);
        if (g_s.state() == Session::PREPARING || g_s.state() == Session::FINISHING) { usleep(500); if (g_s.idle()) break; if (g_s.state() != Session::READY) continue; }
        if (g_s.idle()) break;
        if (started < 0) started = clockPos;
        for (int i = 0; i < 256; i++) in[i] = play(clockPos + i - started, line[(clockPos + i - loop + 48000 * 1000ll) % 48000]);
        g_s.process(in, l, r, 256);
        for (int i = 0; i < 256; i++) line[(clockPos + i) % 48000] = l[i];
        if (heard) heard->insert(heard->end(), l, l + 256);
        clockPos += 256;
        if (!stopped && frames && g_s.position() >= frames) { g_s.stop(); stopped = true; }
        if (pace && n % 8 == 0) usleep(700);
    }
    assert(g_s.takeResult(text, &ok));
    return ok;
}
static int bestShift(const std::vector<int16_t>& a, int ac, const std::vector<int16_t>& b, int bc, int at, int n, int range) {
    double best = -1e30; int s = 0;
    for (int k = -range; k <= range; k++) { double c = 0; for (int i = 0; i < n; i++) c += (double)a[(at + i) * ac] * b[(at + i + k) * bc]; if (c > best) { best = c; s = k; } }
    return s;
}

static void engine() {
    g_s.startThread();
    g_amp.bypass = true; g_amp.set(P_LEVEL, 0);
    { float z[4800] = {}, l[4800], r[4800]; for (int i = 0; i < 10; i++) g_amp.process(z, l, r, 4800); }
    Take t; t.name = "Take 001"; t.dir = base + "/takes/Take 001"; mkdir((base + "/takes").c_str(), 0777); mkdir(t.dir.c_str(), 0777);
    const int kLoop = 1873;                                 // 39 ms round trip
    std::string text;
    Session::Job j; j.kind = Session::RECORD; j.take = t; j.slot = 0; j.latency = kLoop; j.bpm = 133; j.beats = 3; j.countBars = 2; j.click = Session::CLICK_ON;
    for (auto& g : g_s.trackGain) g = 1;
    // Someone who plays exactly what they hear: the metronome itself. It must land on the beat in the file.
    assert(runJob(j, kLoop, 48000 * 6, [](int64_t, float h) { return h * 0.5f; }, &text));
    int ch; auto dry = samples(trackPath(t.dir, 0, false)), amp = samples(trackPath(t.dir, 0, true), &ch);
    assert(ch == 2 && amp.size() == dry.size() * 2 && (int64_t)dry.size() == g_s.recordedFrames());
    for (int b = 1; b < 12; b++) {                         // first sample of each click
        int want = (int)ceil(b * 48000.0 * 60 / 133), at = want - 300; while (abs(dry[at]) < 100) at++;
        assert(at - want >= 0 && at - want < 12);
    }
    assert(abs(bestShift(dry, 1, amp, 2, 48000, 4000, 40)) <= 1);
    puts("  count-in, metronome and timing: on the beat");
    // Track 1 again, as random notes: noise can only match itself at one position.
    std::string e; t.track[0].used = true; assert(deleteTrack(t, 0, &e));
    j.click = Session::CLICK_COUNT_IN; j.take = t; srand(2);
    assert(runJob(j, kLoop, 48000 * 6, [](int64_t, float) { return (rand() / (float)RAND_MAX - 0.5f) * 0.4f; }, &text));
    dry = samples(trackPath(t.dir, 0, false)); amp = samples(trackPath(t.dir, 0, true));
    // Overdub: copies what is heard (track 1 plus clicks); must line up with track 1 to the sample.
    t.track[0].used = true; t.track[0].frames = dry.size(); j.take = t; j.slot = 1; j.click = Session::CLICK_COUNT_IN; g_s.clickGain = 0;
    g_amp.set(P_LEVEL, -30);                                // or the player would hear, and copy, their own copy
    assert(runJob(j, kLoop, 48000 * 5, [](int64_t, float h) { return h; }, &text));
    g_amp.set(P_LEVEL, 0);
    auto two = samples(trackPath(t.dir, 1, false)); int off = bestShift(amp, 2, two, 1, 100000, 6000, 60);
    printf("  overdub offset: %d samples\n", off); assert(abs(off) <= 1 && g_s.diskLate == 0);
    int apart = 0; for (int i = 20000; i < 200000; i++) apart = std::max(apart, abs(two[i] - amp[i * 2]));
    printf("  overdub against what was heard: %d of 32768 apart\n", apart); assert(apart < 900);   // the live copy, 30 dB down
    t.track[1].used = true; t.track[1].frames = two.size();
    // Playback is exactly the file, from the first sample, and stops by itself.
    j.kind = Session::PLAY; j.click = Session::CLICK_OFF; j.take = t; g_s.trackGain[1] = 0; std::vector<float> heard;
    assert(runJob(j, kLoop, 0, [](int64_t, float) { return 0; }, &text, &heard));
    double worst = 0; for (size_t i = 4000; i < dry.size() - 300 && i < heard.size(); i++) worst = std::max(worst, (double)fabsf(heard[i] - amp[i * 2] / 32768.0f));
    printf("  playback error %.5f, %zu of %zu samples\n", worst, heard.size(), dry.size()); assert(worst < 0.001 && heard.size() >= dry.size());
    // From part-way in: playback starts on the exact sample.
    j.start = 100123; heard.clear(); assert(runJob(j, kLoop, 0, [](int64_t, float) { return 0; }, &text, &heard)); worst = 0;
    for (size_t i = 4000; i < 150000; i++) worst = std::max(worst, (double)fabsf(heard[i] - amp[(i + 100123) * 2] / 32768.0f));
    printf("  playback from 2.1 s: error %.5f\n", worst); assert(worst < 0.001 && g_s.diskLate == 0);
    // Punch in at 2.1 s with a bar of count-in: silent before, lined up after, and the waveform matches the file.
    j.kind = Session::RECORD; j.slot = 2; j.countBars = 1; j.click = Session::CLICK_COUNT_IN; j.peaks = std::make_shared<Peaks>(Session::kMaxFrames / Peaks::kStep + 1);
    g_amp.set(P_LEVEL, -30); assert(runJob(j, kLoop, 48000 * 5, [](int64_t, float h) { return h; }, &text)); g_amp.set(P_LEVEL, 0);
    { auto p = samples(trackPath(t.dir, 2, false)), pa = samples(trackPath(t.dir, 2, true)); int far = 0; for (int i = 0; i < 100123; i++) assert(p[i] == 0 && pa[i * 2] == 0);
      for (int i = 100400; i < 220000; i++) far = std::max(far, abs(p[i] - amp[i * 2])); printf("  punch-in against what was heard: %d of 32768 apart\n", far); assert(far < 900 && pa.size() == p.size() * 2);
      for (int k = 0; k < j.peaks->ready; k++) { int m = 0; for (int i = k * 960; i < (k + 1) * 960; i++) m = std::max(m, std::max(abs(pa[i * 2]), abs(pa[i * 2 + 1]))); assert(j.peaks->v[k] == Peaks::scale(m)); }
      assert(j.peaks->ready >= (int)p.size() / 960 - 1);
      t.track[2].used = true; t.track[2].frames = p.size(); static Waves w; w.startThread(); auto q = w.get(t, 2); for (int i = 0; i < 400 && q->ready < (int)q->v.size(); i++) usleep(5000);
      assert(q->ready == (int)q->v.size() && w.get(t, 2) == q && !w.get(t, 3)); for (int k = 0; k < j.peaks->ready; k++) assert(q->v[k] == j.peaks->v[k]); usleep(50000); }
    // Stopping in the count-in leaves nothing, even though silence was already written.
    assert(deleteTrack(t, 2, &e)); j.take = t; assert(!runJob(j, 0, 60000, [](int64_t, float) { return 0; }, &text) && text == "Nothing recorded" && !exists(trackPath(t.dir, 2, true)));
    j.start = 0; j.peaks = nullptr; j.countBars = 2;
    // Never overwrites a track.
    j.kind = Session::RECORD; j.slot = 0; assert(!runJob(j, 0, 4800, [](int64_t, float) { return 0; }, &text)); puts(("  " + text).c_str());
    assert(samples(trackPath(t.dir, 0, false)) == dry);
    // Stopped during the count-in: nothing is left behind.
    j.slot = 2; j.click = Session::CLICK_ON; assert(!runJob(j, 0, -20000, [](int64_t, float) { return 0; }, &text)); assert(text == "Nothing recorded" && !exists(trackPath(t.dir, 2, true)) && !exists(trackPath(t.dir, 2, false)));
    // Disk full part-way: the recording stops, says so, and what was saved opens.
    j.click = Session::CLICK_OFF; signal(SIGXFSZ, SIG_IGN); struct rlimit old, lim; getrlimit(RLIMIT_FSIZE, &old); lim = old; lim.rlim_cur = 400000; setrlimit(RLIMIT_FSIZE, &lim);
    bool ok = runJob(j, 0, 48000 * 20, [](int64_t n, float) { return 0.2f * sinf(n * 0.05f); }, &text); setrlimit(RLIMIT_FSIZE, &old);
    puts(("  " + text).c_str()); assert(!ok && text.find("DISK PROBLEM") == 0 && samples(trackPath(t.dir, 2, true)).size() > 100000);
    t.track[2].used = true; assert(deleteTrack(t, 2, &e));
    // A crash mid-recording: the file on disk is already playable.
    { WavOut w; assert(w.open(base + "/crash.wav", 1)); std::vector<int16_t> x(100000, 1000); assert(w.write(x.data(), 100000)); assert(samples(base + "/crash.wav").size() >= 96000); w.close(); }
    // Export: the mix is the sum of the tracks at their volumes, muted ones left out; twice makes two folders.
    j.kind = Session::EXPORT; t.track[0].db = -6; j.take = t; j.exportBase = base;
    assert(runJob(j, 0, 0, [](int64_t, float) { return 0; }, &text)); puts(("  " + text).c_str());
    std::string x = base + "/exports/Take 001/Take 001 - "; auto mix = samples(x + "Mix.wav", &ch); assert(ch == 2 && mix.size() == amp.size());
    auto amp2 = samples(trackPath(t.dir, 1, true)); worst = 0;
    for (size_t i = 0; i < mix.size(); i++) worst = std::max(worst, fabs(mix[i] - (amp[i] * 0.5012 + (i < amp2.size() ? amp2[i] : 0))));
    printf("  mix error %.1f of 32768\n", worst); assert(worst < 3);
    assert(samples(x + "Track 1 Dry.wav") == dry && samples(x + "Track 2 Amp.wav") == amp2);
    t.track[1].mute = true; j.take = t; assert(runJob(j, 0, 0, [](int64_t, float) { return 0; }, &text)); mix = samples(base + "/exports/Take 001 (2)/Take 001 - Mix.wav"); assert(abs(mix[200000] - amp[200000] * 0.5012) < 3);
    // Timing test: finds the round trip through noise and either polarity; refuses silence.
    j.kind = Session::CALIBRATE; srand(5);
    for (int loop : {620, 5000, 12000}) {
        assert(runJob(j, loop, 0, [&](int64_t, float h) { return h * (loop == 5000 ? -0.01f : 0.03f) + (rand() / (float)RAND_MAX - 0.5f) * 0.004f; }, &text));
        printf("  loop %d: %s\n", loop, text.c_str()); assert(abs(g_s.measuredLatency() - loop) <= 6);
    }
    assert(!runJob(j, 900, 0, [](int64_t, float) { return (rand() / (float)RAND_MAX - 0.5f) * 0.004f; }, &text)); puts(("  " + text).c_str());
    assert(!runJob(j, 900, 0, [](int64_t n, float) { return 0.01f * sinf(n * 0.0079f); }, &text));   // mains hum
}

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
    g_cap.ain = {mOpen, mHq, mInput, aClose, aSilent}; g_cap.ainOk = true; micOneSilent = false;
    g_mon.out = {oOpen, oOut, oClose}; g_mon.effectMs = Amp::latencyMs();
    g_mon.effect = [](const float* in, float* l, float* r, int n) { g_s.process(in, l, r, n); };
    g_cap.sink = [](const int16_t* p, int n, int c) { g_mon.push(p, n, c); };
    g_log.base = base; g_s.startThread(); g_cap.start();
    mkdir((base + "/takes").c_str(), 0777); mkdir((base + "/takes/Take 007").c_str(), 0777); mkdir((base + "/takes/not a take").c_str(), 0777);   // names go on after the highest
    app = new App(g_amp, g_s); app->start(base);
    until([] { return g_cap.good() && g_mon.flowing; }, "live");
    row(6); press(B_LEFT); assert(app->ui.rows[6].value == "Off");         // no metronome, no count-in
    press(B_OPTIONS); assert(app->selected() == -1);
    press(B_SQUARE); run(1.5); assert(app->ui.light == 1); press(B_SQUARE); until([] { return says("Saved Take 008, track 1"); }, "first take");
    row(0); press(B_LEFT); press(B_LEFT); press(B_TRIANGLE); assert(app->all()[1].track[0].mute && app->all()[1].track[0].db == -2); press(B_TRIANGLE);
    press(B_SQUARE); run(1); press(B_CROSS); until([] { return says("Saved Take 008, track 2"); }, "overdub");
    row(5); press(B_RIGHT); assert(says("Tempo is fixed") && app->ui.rows[5].value == "100 BPM");
    for (int k = 3; k <= 4; k++) { press(B_SQUARE); run(0.6); press(B_SQUARE); until([&] { return says(("track " + std::to_string(k)).c_str()) && says("Saved"); }, "more tracks"); }
    press(B_SQUARE); assert(says("4 tracks") && g_s.idle());
    press(B_CROSS); run(0.4); assert(app->ui.light == 2); press(B_SQUARE); until([] { return g_s.idle(); }, "stop"); run(0.1);    // SQUARE while playing only stops
    assert(app->all()[1].used() == 4);
    row(1); press(B_CIRCLE); assert(!app->ui.ask[0].empty()); press(B_SQUARE); assert(app->ui.ask[0].empty() && app->all()[1].used() == 4 && g_s.idle());
    press(B_CIRCLE); press(B_CROSS); assert(!app->all()[1].track[1].used && !exists(base + "/takes/Take 008/track2-dry.wav") && exists(base + "/takes/Take 008/track1-dry.wav"));
    press(B_SQUARE); run(0.8); press(B_SQUARE); until([] { return says("Saved Take 008, track 2"); }, "fill the gap");             // the free slot is used again
    press(B_OPTIONS); assert(app->selected() == -1); row(6); press(B_RIGHT); press(B_SQUARE); run(0.4); assert(app->ui.light == 3); press(B_SQUARE);
    until([] { return says("Nothing recorded"); }, "cancel in count-in"); assert(app->all().size() == 2 && !exists(base + "/takes/Take 009"));
    puts("  record, overdub, mix, delete track, cancel: ok");
    // Vocals from the microphone over the guitar, then back.
    press(B_L1); press(B_R1); page(PAGE_TAKES); row(1); row(0); page(PAGE_RECORD); row(1); press(B_CIRCLE); press(B_CROSS);
    row(4); press(B_RIGHT); assert(app->ui.rows[4].value == "Microphone" && says("headphones")); until([] { return micOpens > 0 && g_cap.good() && g_mon.flowing; }, "mic live"); run(0.3);
    press(B_SQUARE); run(3.2); assert(app->ui.light == 1); press(B_SQUARE); until([] { return says("Saved Take 008, track 2"); }, "vocals"); assert(app->all()[1].track[1].sound == "Vocal" && app->all()[1].track[0].sound == "Clean");
    { auto v = samples(base + "/takes/Take 008/track2-dry.wav"); int jump = 0; for (size_t i = 100; i < v.size(); i++) jump = std::max(jump, abs(v[i] - v[i - 1])); printf("  mic take: %zu samples, biggest step %d\n", v.size(), jump); assert(v.size() > 30000 && jump < 700); }
    page(PAGE_AMP); assert(app->ui.rows[0].value == "Vocal" && app->ui.rows[3].name == "Compressor"); page(PAGE_RECORD);
    row(4); press(B_LEFT); until([] { return g_cap.good(); }, "guitar back"); micPlugged = false; press(B_RIGHT); run(1); press(B_SQUARE); assert(says("Microphone is not running")); press(B_LEFT); until([] { return g_cap.good(); }, "guitar again"); run(0.3);
    puts("  microphone over guitar, and a missing microphone: ok");
    page(PAGE_AMP); row(3); press(B_RIGHT); press(B_RIGHT); std::string drive = app->ui.rows[3].value; row(0); press(B_RIGHT); assert(app->ui.rows[0].value == "Crunch"); press(B_LEFT); assert(app->ui.rows[3].value == drive && drive == "4.0");
    row(2); run(1.0, B_RIGHT); assert(app->ui.rows[2].value != "+0 dB");                                                           // holding repeats
    page(PAGE_EFFECTS); row(2); press(B_RIGHT); assert(app->ui.rows[2].value == "0.5");
    page(PAGE_TAKES); assert(app->ui.rows.size() == 2 && app->ui.rows[0].name == "Take 008"); row(1); row(0); press(B_CIRCLE); until([] { return says("Exported to"); }, "export"); puts(("  " + app->ui.message).c_str());
    press(B_TRIANGLE); press(B_CIRCLE); assert(exists(base + "/takes/Take 008")); 
    row(1); { FILE* f = fopen((base + "/takes/Take 007/mine.txt").c_str(), "w"); fclose(f); } press(B_TRIANGLE); press(B_CROSS); assert(exists(base + "/takes/Take 007/mine.txt") && says("other files"));   // a file that is not ours survives
    row(1); row(0); press(B_TRIANGLE); press(B_CROSS); assert(!exists(base + "/takes/Take 008") && says("Deleted Take 008") && exists(base + "/takes/not a take") && exists(base + "/exports/Take 008/Take 008 - Mix.wav"));
    puts("  take list, export, delete: ok");
    page(PAGE_SETUP); row(0); press(B_RIGHT); press(B_RIGHT); row(3); press(B_RIGHT); run(0.5); press(B_LEFT); row(4); press(B_RIGHT); until([] { return !g_cap.good(); }, "usb stop"); until([] { return g_cap.good(); }, "usb restart");
    row(1); press(B_CROSS); assert(app->ui.light == 3); until([] { return says("Could not hear"); }, "timing test"); assert(app->listenMs() == 2);
    run(1.8); assert(exists(base + "/settings.txt"));
    App* again = new App(g_amp, g_s); again->start(base); std::swap(app, again); run(0.2); assert(app->listenMs() == 2); page(PAGE_AMP); assert(app->ui.rows[3].value == drive);
    { FILE* f = fopen((base + "/settings.txt").c_str(), "w"); fputs("sound=99\nbpm=nan\nsafety=-5\ns9.x=1\ns0.Drive=1e30\ns0.cab=\n===\nusb", f); fclose(f); }
    again = new App(g_amp, g_s); again->start(base); std::swap(app, again); run(0.3); puts("  settings survive a restart, and damage: ok");
    srand(9); for (int i = 0; i < 700; i++) { static const uint32_t all[] = {B_OPTIONS, B_UP, B_RIGHT, B_DOWN, B_LEFT, B_L1, B_R1, B_TRIANGLE, B_CIRCLE, B_CROSS, B_SQUARE, B_TOUCH}; uint32_t b = all[rand() % 12]; app->tick(b, b, Capture::nowUs()); usleep(8000); assert(app->ui.row >= 0 && app->ui.rows.size() < 200); }
    until([] { if (!g_s.idle()) g_s.stop(); return g_s.idle(); }, "random buttons");
    puts("  700 random buttons: ok");
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    assert(argc == 3); base = argv[2];
    if (!strcmp(argv[1], "engine")) engine(); else appTest();
    puts("PASSED"); fflush(stdout); _exit(0);
}
