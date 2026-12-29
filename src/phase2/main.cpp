// Phase 2: hear the guitar live, with adjustable buffers and a count of every dropout.
#include <orbis/AudioOut.h>
#include <orbis/SystemService.h>
#include <orbis/UserService.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include "../common/capture.h"
#include "../common/log.h"
#include "../common/monitor.h"
#include "../common/ps4_inputs.h"
#include "../common/ps4_platform.h"
#include "screen.h"

static int32_t outOpen(uint32_t frames) {
    // The system user, port and format are those of the OpenOrbis audio-wav sample.
    int32_t h = sceAudioOutOpen(ORBIS_USER_SERVICE_USER_ID_SYSTEM, ORBIS_AUDIO_OUT_PORT_TYPE_MAIN, 0, frames, 48000,
                                ORBIS_AUDIO_OUT_PARAM_FORMAT_S16_STEREO);
    return h == 0 ? -1 : h;  // the sample treats 0 as a failure too
}

// 0x100 is the most urgent (OpenOrbis user.h). Stay a little below it. The result is logged from the screen thread.
static std::atomic<int> g_audioPrio{1}, g_usbPrio{1};
static void audioPrio() { g_audioPrio = scePthreadSetprio(scePthreadSelf(), ORBIS_KERNEL_PRIO_FIFO_HIGHEST + 20); }
static void usbPrio() { g_usbPrio = scePthreadSetprio(scePthreadSelf(), ORBIS_KERNEL_PRIO_FIFO_HIGHEST + 10); }

static float toDb(int peak) { return peak > 0 ? 20 * log10f(peak / 32768.0f) : -96; }

static const int kSafety[] = {32, 64, 128, 256, 384, 512, 768, 1024, 2048}, kBlocks[] = {256, 512, 1024}, kUsb[] = {1, 2, 4, 8};
static const char* const kModes[] = {"Safe", "Fast", "Fastest"};
template <int N> static bool step(const int (&list)[N], int& i, int d) {
    int j = i + d;
    if (j < 0 || j >= N) return false;
    i = j;
    return true;
}

static std::string saveOutput() {
    char when[32];
    time_t t = time(nullptr);
    struct tm tm;
    gmtime_r(&t, &tm);
    strftime(when, sizeof when, "%Y%m%d-%H%M%S", &tm);
    std::string dir = g_log.base + "/recordings", p = dir + "/phase2-output-" + when + ".wav";
    mkdir(dir.c_str(), 0777);
    bool ok = writeWav(p.c_str(), g_mon.rec, g_mon.recPos, 2, 48000);
    g_log.line("%s %s", ok ? "Saved" : "SAVE FAILED", p.c_str());
    return ok ? "Saved both recordings in " + dir : "SAVE FAILED " + p;
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    bool logOk = g_log.open("phase2");
    g_log.line("Couch Recorder phase 2, built " __DATE__ " " __TIME__);
    if (!logOk) g_log.line("NO LOG FILE: %s", g_log.openErrors.c_str());
    static Canvas canvas;
    if (!canvas.loadFont("/app0/assets/fonts/Gontserrat-Regular.ttf")) g_log.line("FONT LOAD FAILED");
    static Screen screen;
    int32_t rc = screen.init();
    g_log.line("screen init 0x%08X %s", (unsigned)rc, screen.failedCall);
    if (rc < 0) for (;;) sceKernelUsleep(1000000);
    static Pad pad;
    g_log.line("controller open 0x%08X", (unsigned)pad.init());
    sceSystemServiceHideSplashScreen();

    MonitorState s;
    s.status = "Loading libraries";
    s.record = "X records 10 seconds of the guitar and of the output";
    drawMonitor(canvas, s);
    screen.present(canvas);

    int iSafety = 1, iBlock = 0, iUsb = 0, gain = 0;
    loadInputApis(false);
    rc = sceAudioOutInit();
    g_log.line("sceAudioOutInit = 0x%08X", (unsigned)rc);
    // Evidence only: does this firmware take blocks shorter than 256? Not used either way.
    for (uint32_t n : {64u, 128u}) {
        int32_t h = outOpen(n);
        g_log.line("test open, %u-frame block = 0x%08X", n, (unsigned)h);
        if (h > 0) g_log.line("  close = 0x%08X", (unsigned)sceAudioOutClose(h));
    }
    g_mon.out = {outOpen, sceAudioOutOutput, sceAudioOutClose};
    g_mon.onThread = audioPrio;
    g_cap.filePrefix = "phase2-guitar";
    g_cap.onRunB = usbPrio;
    g_cap.sink = [](const int16_t* p, int n, int ch) { g_mon.push(p, n, ch); };

    auto settings = [&] {
        g_mon.safety = kSafety[iSafety];
        g_mon.inputBlock = kUsb[iUsb] * 48;
        g_cap.usbMs = kUsb[iUsb];
        g_mon.gainDb = (float)gain;
        g_log.line("settings: safety %d, output block %d, usb %d ms, volume %+d dB, mode %s", kSafety[iSafety],
                   kBlocks[iBlock], kUsb[iUsb], gain, kModes[g_mon.mode]);
    };
    int32_t portRc = 0;
    int portAge = 0;
    auto openPort = [&] {
        g_mon.stop();
        g_mon.block = kBlocks[iBlock];
        portRc = g_mon.start();
        portAge = 0;
        g_log.line("audio out open, %d-frame block = 0x%08X", g_mon.block, (unsigned)portRc);
    };
    uint32_t lostBase = 0;
    auto lost = [&] { return g_cap.usbLate + g_cap.usbPacketErrors - lostBase; };
    auto zero = [&] { g_mon.resetCounters(); lostBase = g_cap.usbLate + g_cap.usbPacketErrors; };

    settings();
    openPort();
    g_cap.start();
    g_cap.request(Capture::RUN_B);
    const int64_t clock0 = Capture::nowUs();
    const time_t wall0 = time(nullptr);
    bool clockChecked = false;
    int64_t lastLog = 0, zeroAt = 0, usbRestart = 0;
    bool wasGood = false, wantSave = false;
    int inPeak = 0, outPeak = 0;
    float inLevel = -96, outLevel = -96;
    for (;; s.frame++) {
        uint32_t p = pad.poll();
        int64_t now = Capture::nowUs();
        if (++portAge == 30 && portRc > 0) g_log.line("thread priority: audio 0x%08X", (unsigned)g_audioPrio.load());

        if (p & ORBIS_PAD_BUTTON_UP) s.row = (s.row + 4) % 5;
        if (p & ORBIS_PAD_BUTTON_DOWN) s.row = (s.row + 1) % 5;
        int d = p & ORBIS_PAD_BUTTON_RIGHT ? 1 : p & ORBIS_PAD_BUTTON_LEFT ? -1 : 0;
        bool busy = wantSave || g_cap.recording();
        if (d && busy && s.row != 0) { s.record = "Wait for the recording to finish"; d = 0; }
        if (d) {
            bool changed = false;
            if (s.row == 0) { int g = gain + d * 2; if (g >= -30 && g <= 30) { gain = g; changed = true; } }
            if (s.row == 1) changed = step(kSafety, iSafety, d);
            if (s.row == 2) changed = step(kBlocks, iBlock, d);
            if (s.row == 3) changed = step(kUsb, iUsb, d);
            if (s.row == 4) {
                int m = g_mon.mode + d;
                if (m >= 0 && m <= 2) { g_mon.stop(); g_mon.mode = (Monitor::Mode)m; changed = true; }
            }
            if (changed) {
                settings();
                if (s.row == 2 || s.row == 4) openPort();
                if (s.row == 3) { g_cap.request(Capture::IDLE); usbRestart = now + 500000; }
                if (s.row) zeroAt = now + 1500000;  // don't count the restart itself
            }
        }
        if (usbRestart && now > usbRestart && !g_cap.good()) { usbRestart = 0; g_cap.request(Capture::RUN_B); }
        if (p & ORBIS_PAD_BUTTON_TRIANGLE) { g_mon.muted = !g_mon.muted; g_log.line("muted %d", g_mon.muted.load()); }
        if (p & ORBIS_PAD_BUTTON_SQUARE) { zero(); g_log.line("counters zeroed"); }
        if ((p & ORBIS_PAD_BUTTON_CROSS) && !busy) {
            if (portRc > 0 && g_cap.startRecording()) {
                g_mon.recPos = 0; g_mon.recState = 1; wantSave = true;
                g_log.line("Recording started");
            } else s.record = "Nothing to record yet";
        }
        std::string guitar;
        if (g_cap.finishRecording(&guitar) && wantSave) {
            sceKernelUsleep(50000);  // the output ends a moment after the input
            g_mon.recState = 0;
            sceKernelUsleep(50000);
            s.record = guitar.compare(0, 5, "Saved") == 0 ? saveOutput() : guitar;
            wantSave = false;
        }
        bool good = g_cap.good();
        if (good && !wasGood) {
            g_log.line("thread priority: usb 0x%08X", (unsigned)g_usbPrio.load());
            zeroAt = now + 1500000;
        }
        wasGood = good;
        if (zeroAt && now > zeroAt) { zeroAt = 0; zero(); }

        int a = g_cap.peak.exchange(0), b = g_mon.outPeak.exchange(0);
        if (a > inPeak) inPeak = a;
        if (b > outPeak) outPeak = b;
        float ia = toDb(a), ob = toDb(b);
        inLevel = ia > inLevel ? ia : inLevel - 1.2f;
        outLevel = ob > outLevel ? ob : outLevel - 1.2f;
        s.inDb = inLevel = inLevel < -96 ? -96 : inLevel;
        s.outDb = outLevel = outLevel < -96 ? -96 : outLevel;
        s.muted = g_mon.muted;
        s.underruns = zeroAt ? 0 : g_mon.underruns.load();
        s.late = zeroAt ? 0 : g_mon.lateBlocks + g_mon.outErrors;
        s.inputLost = zeroAt ? 0 : lost();
        s.latency = g_mon.latencyMs();
        s.recording = wantSave;
        if (wantSave) s.record = "Recording " + std::to_string((int)g_cap.recordedSeconds()) + " of 10 seconds";

        char t[200];
        s.ok = false;
        if (portRc <= 0) { snprintf(t, sizeof t, "AUDIO OUTPUT FAILED: 0x%08X", (unsigned)portRc); s.status = t; }
        else if (g_mon.outErrors && g_mon.lastError) { snprintf(t, sizeof t, "Output error 0x%08X", (unsigned)g_mon.lastError.load()); s.status = t; }
        else if (!good) s.status = g_cap.status();
        else if (now - g_cap.lastBlockUs > 3000000) s.status = "STUCK: no sound data. Replug the cable.";
        else if (!g_mon.flowing) s.status = "Filling the buffer";
        else { s.ok = true; s.status = "LIVE: play your guitar"; }

        s.names[0] = "Volume";        s.values[0] = (gain > 0 ? "+" : "") + std::to_string(gain) + " dB";
        s.hints[0] = "only changes this app";
        s.names[1] = "Safety buffer"; snprintf(t, sizeof t, "%.1f ms", kSafety[iSafety] / 48.0); s.values[1] = t;
        s.hints[1] = "raise if Underruns climbs";
        s.names[2] = "Output block";  snprintf(t, sizeof t, "%.1f ms", kBlocks[iBlock] / 48.0); s.values[2] = t;
        s.hints[2] = "raise if Late blocks climbs";
        s.names[3] = "USB block";     s.values[3] = std::to_string(kUsb[iUsb]) + " ms";
        s.hints[3] = "raise if Input gaps climbs";
        s.names[4] = "Output mode";   s.values[4] = kModes[g_mon.mode];
        s.hints[4] = "Fast or Safe if it crackles with no counts";
        snprintf(t, sizeof t, "in %d Hz   out %d Hz   buffered %.1f ms   clock drift %+d ppm   clipped %d", good ? g_cap.measuredRate() : 0,
                 g_mon.outRate(), g_mon.bufferedMs(), g_mon.driftPpm.load(), g_mon.clipped.load());
        s.detail = t;
        s.log = g_log.path.empty() ? "NO LOG FILE" : "log: " + g_log.path;

        if (!clockChecked && time(nullptr) - wall0 >= 20) {
            clockChecked = true;
            double r = (now - clock0) / 1e6 / (double)(time(nullptr) - wall0);
            g_log.line("clock check: app clock runs at %.2f of real time%s", r, r > 0.93 && r < 1.07 ? ", OK" : "  WRONG, ignore rates and late counts");
        }
        if (now - lastLog > 5000000) {
            lastLog = now;
            int low = g_mon.lowest.exchange(1 << 30);
            g_log.line("est %.1f ms, underruns %u, late %u, input late %u, packet errors %u, skips %u, overflows %u, out errors %u (0x%X) | "
                       "in %d Hz out %d Hz, avg %.1f ms, lowest %d, drift %d ppm, render max %d us | in %.0f out %.0f dBFS, clipped %d",
                       g_mon.latencyMs(), g_mon.underruns.load(), g_mon.lateBlocks.load(), g_cap.usbLate.load(),
                       g_cap.usbPacketErrors.load(), g_mon.skips.load(), g_mon.overflows.load(), g_mon.outErrors.load(),
                       (unsigned)g_mon.lastError.load(), good ? g_cap.measuredRate() : 0, g_mon.outRate(), g_mon.bufferedMs(),
                       low == 1 << 30 ? -1 : low, g_mon.driftPpm.load(), g_mon.workUs.exchange(0), toDb(inPeak), toDb(outPeak),
                       g_mon.clipped.load());
            inPeak = outPeak = 0;
        }
        drawMonitor(canvas, s);
        screen.present(canvas);
    }
}
