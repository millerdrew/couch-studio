// Usage: test_monitor <clock|live|amp>. PC test with a simulated output port; proves app logic, not PS4 behaviour.
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <algorithm>
#include <vector>
#include "../src/common/capture.h"
#include "../src/common/monitor.h"
#include "../src/dsp/amp.h"

static double ph;
static int16_t tone() { ph += 440 * 2 * M_PI / 48000; return (int16_t)(8000 * sin(ph)); }

// Virtual time: input lumps and a clock that is off by ppm, against output blocks.
static void clockTest(double ppm, int usb, int block, int safety, double seconds) {
    static Monitor* m; delete m; m = new Monitor;
    m->safety = safety; m->inputBlock = usb;
    double inDue = 0, step = usb / (48000 * (1 + ppm * 1e-6));
    int16_t in[768], out[2048];
    std::vector<int16_t> all;
    double sum = 0; long count = 0;
    for (long b = 0; b * block / 48000.0 < seconds; b++) {
        double now = b * block / 48000.0;
        while (inDue <= now) { for (int i = 0; i < usb; i++) in[i] = tone(); m->push(in, usb, 1); inDue += step; }
        m->render(out, block);
        if (now > seconds / 2) { sum += m->driftPpm; count++; }
        for (int i = 0; i < block; i++) { assert(out[i * 2] == out[i * 2 + 1]); all.push_back(out[i * 2]); }
    }
    int jump = 0;
    for (size_t i = 48000; i < all.size(); i++) jump = std::max(jump, abs(all[i] - all[i - 1]));
    printf("  %+.0f ppm usb %d block %d safety %d: underruns %u skips %u mean drift %.0f ppm, avg %.2f ms, biggest step %d\n", ppm, usb, block,
           safety, m->underruns.load(), m->skips.load(), sum / count, m->bufferedMs(), jump);
    assert(m->underruns == 0 && m->skips == 0 && m->overflows == 0);
    // The instant value wobbles as the two block patterns slide past each other; the average must not.
    assert(fabs(sum / count - ppm) < 25);
    assert(fabs(m->bufferedMs() * 48 - (safety + usb / 2)) < 64);
    assert(jump < 500);  // a clean 440 Hz tone at this level never steps more than 461
}

// Input stops, returns, and stalls: gaps are counted and faded, never clicked.
static void gapTest() {
    static Monitor m;
    m.safety = 256; m.inputBlock = 192;
    int16_t in[192], out[512];
    std::vector<int16_t> all;
    auto feed = [&](int blocks) { for (int b = 0; b < blocks; b++) { for (int16_t& v : in) v = tone(); m.push(in, 192, 1); } };
    auto play = [&](int n) { for (int b = 0; b < n; b++) { m.render(out, 256); for (int i = 0; i < 256; i++) all.push_back(out[i * 2]); } };
    int owed = 0;                                    // 4 input blocks per 3 output blocks, evenly spread
    auto both = [&](int n) { for (int b = 0; b < n * 3; b++) { for (owed += 256; owed >= 192; owed -= 192) feed(1); play(1); } };
    both(100); assert(m.flowing && m.underruns == 0);
    play(20);  assert(!m.flowing && m.underruns == 1);
    both(100); assert(m.flowing && m.underruns == 1);
    feed(40);  play(1); assert(m.skips == 1);         // 160 ms arrives at once
    both(100); assert(m.underruns == 1);
    m.safety = 1024; both(100); assert(m.flowing && m.underruns == 1);  // a setting change is not an underrun
    feed(200); assert(m.overflows > 0);
    m.muted = true; both(100); assert(abs(all.back()) <= 1);
    m.muted = false; m.gainDb = 30; m.recState = 1; both(100); assert(m.clipped > 0);
    both(700); assert(m.recState == 2 && m.recPos == Monitor::kRecFrames);
    int jump = 0;
    size_t end = 256 * 3 * 400;
    for (size_t i = 1; i < all.size() && i < end; i++) jump = std::max(jump, abs(all[i] - all[i - 1]));
    printf("  gaps: biggest step %d\n", jump);
    assert(jump < 1000);
}

// Simulated port: one block playing, one waiting, like the PS4's as described by shadPS4.
static int frames; static int64_t slotFree; static int opens, closes;
static int32_t oOpen(uint32_t n) { frames = n; slotFree = 0; opens++; return 0x20000001; }
static int32_t oOut(int32_t, const void* p) {
    int64_t now = Capture::nowUs();
    if (slotFree > now) usleep(slotFree - now);
    if (p) { now = Capture::nowUs(); int64_t len = frames * 1000000LL / 48000; slotFree = std::max(slotFree + len, now - len); }
    return frames;
}
static int32_t oClose(int32_t) { closes++; return 0; }
static void live() {
    g_mon.out = {oOpen, oOut, oClose};
    g_mon.safety = 2048; g_mon.inputBlock = 192;
    std::atomic<bool> stop{false};
    std::thread feeder([&] {
        int64_t due = Capture::nowUs(); int16_t in[192];
        while (!stop) { for (int16_t& v : in) v = tone(); g_mon.push(in, 192, 1); due += 4000; int64_t w = due - Capture::nowUs(); if (w > 0) usleep(w); }
    });
    for (int block : {256, 512, 1024}) for (int mode : {0, 1, 2}) {
        g_mon.stop(); g_mon.block = block; g_mon.mode = (Monitor::Mode)mode;
        assert(g_mon.start() > 0);
        usleep(2500000);
        printf("  block %d %s: out %d Hz, underruns %u, late %u, est %.1f ms\n", block, mode == 0 ? "safe" : mode == 1 ? "fast" : "fastest", g_mon.outRate(),
               g_mon.underruns.load(), g_mon.lateBlocks.load(), g_mon.latencyMs());
        assert(g_mon.flowing && abs(g_mon.outRate() - 48000) < 1000 && g_mon.outErrors == 0);
    }
    g_mon.stop();
    stop = true; feeder.join();
    assert(opens == 9 && closes == 9);
}

// The amp on the audio thread while another thread changes sounds and cabs, as the Phase 3 screen does.
static Amp g_amp;
static void ampLive() {
    g_mon.out = {oOpen, oOut, oClose};
    g_mon.safety = 2048; g_mon.inputBlock = 192;
    g_mon.effect = [](const float* in, float* l, float* r, int n) { g_amp.process(in, l, r, n); };
    std::atomic<bool> stop{false};
    std::thread feeder([&] {
        int64_t due = Capture::nowUs(); int16_t in[192];
        while (!stop) { for (int16_t& v : in) v = tone(); g_mon.push(in, 192, 1); due += 4000; int64_t w = due - Capture::nowUs(); if (w > 0) usleep(w); }
    });
    assert(g_mon.start() > 0);
    g_mon.recPos = 0; g_mon.recState = 1;
    static CabIr ir; int swaps = 0; bool spread = false;
    for (int i = 0; g_mon.recState == 1 && i < 1200; i++) {
        g_amp.set(i % P_COUNT, kParams[i % P_COUNT].min + (i % 5) * 0.25f * (kParams[i % P_COUNT].max - kParams[i % P_COUNT].min));
        if (i % 20 == 0) g_amp.load(kPresets[i / 20 % 3]);
        makeCab(i % 3, &ir);
        swaps += g_amp.setCab(ir);
        g_amp.bypass = i % 50 > 45;
        usleep(10000);
    }
    g_mon.stop(); stop = true; feeder.join();
    int pk = 0; for (int i = 0; i < g_mon.recPos; i++) { pk = std::max(pk, abs(g_mon.rec[i * 2])); spread |= g_mon.rec[i * 2] != g_mon.rec[i * 2 + 1]; }
    printf("  amp live: %d cab swaps, peak %d, underruns %u, render max %d us\n", swaps, pk, g_mon.underruns.load(), g_mon.workUs.load());
    assert(g_mon.recState == 2 && swaps > 100 && pk > 3000 && pk <= 29300 && spread);
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    assert(argc >= 2);
    if (!strcmp(argv[1], "clock")) {
        for (double ppm : {-500., -100., 0., 100., 500.}) clockTest(ppm, 192, 256, 256, 240);
        clockTest(200, 48, 256, 64, 240);
        clockTest(100, 768, 256, 64, 240);      // the 16 kHz microphone
        clockTest(-100, 128, 256, 64, 240);     // the 48 kHz microphone
        clockTest(-200, 384, 1024, 512, 240);
        gapTest();
    } else if (!strcmp(argv[1], "amp")) ampLive();
    else live();
    puts("PASSED");
}
