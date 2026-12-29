// Phase 3: the live guitar through the amp simulator.
#include <orbis/AudioOut.h>
#include <orbis/SystemService.h>
#include <orbis/UserService.h>
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <algorithm>
#include <vector>
#include "../common/capture.h"
#include "../common/log.h"
#include "../common/monitor.h"
#include "../common/ps4_inputs.h"
#include "../common/ps4_platform.h"
#include "../dsp/amp.h"
#include "../dsp/ir_loader.h"
#include "screen.h"

static Amp g_amp;
static const int kRows = P_LEVEL + 1;       // the delay and tremolo came in Phase 4

struct Cab { std::string name, path; };     // built-ins have no path; the index is makeCab's
static std::vector<Cab> listCabs() {
    std::vector<Cab> v = {{"Off", ""}, {"Open 1x12", ""}, {"Closed 4x12", ""}};
    std::string dir = g_log.base + "/irs";
    mkdir(dir.c_str(), 0777);
    std::vector<std::string> files;
    if (DIR* d = opendir(dir.c_str())) {
        while (dirent* e = readdir(d)) {
            std::string n = e->d_name;
            size_t k = n.size();
            if (k > 4 && n[0] != '.' && (n.compare(k - 4, 4, ".wav") == 0 || n.compare(k - 4, 4, ".WAV") == 0)) files.push_back(n);
        }
        closedir(d);
    } else g_log.line("cannot list %s", dir.c_str());
    std::sort(files.begin(), files.end());
    if (files.size() > 100) files.resize(100);
    for (auto& f : files) v.push_back({f.substr(0, f.size() - 4), dir + "/" + f});
    g_log.line("cabs: 2 built in, %d files in %s", (int)files.size(), dir.c_str());
    return v;
}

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
    std::string dir = g_log.base + "/recordings", p = dir + "/phase3-output-" + when + ".wav";
    mkdir(dir.c_str(), 0777);
    bool ok = writeWav(p.c_str(), g_mon.rec, g_mon.recPos, 2, 48000);
    g_log.line("%s %s", ok ? "Saved" : "SAVE FAILED", p.c_str());
    return ok ? "Saved both recordings in " + dir : "SAVE FAILED " + p;
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    bool logOk = g_log.open("phase3");
    g_log.line("Couch Recorder phase 3, built " __DATE__ " " __TIME__);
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

    AmpState s;
    s.status = "Loading libraries";
    s.record = "X records 10 seconds, dry and through the amp";
    drawAmp(canvas, s);
    screen.present(canvas);

    int iSafety = 1, iBlock = 0, iUsb = 0;
    loadInputApis(false);
    rc = sceAudioOutInit();
    g_log.line("sceAudioOutInit = 0x%08X", (unsigned)rc);
    g_mon.out = {outOpen, sceAudioOutOutput, sceAudioOutClose};
    g_mon.onThread = audioPrio;
    g_mon.effect = [](const float* in, float* l, float* r, int n) { g_amp.process(in, l, r, n); };
    g_mon.effectMs = Amp::latencyMs();
    g_cap.filePrefix = "phase3-guitar";
    g_cap.onRunB = usbPrio;
    g_cap.sink = [](const int16_t* p, int n, int ch) { g_mon.push(p, n, ch); };

    auto settings = [&] {
        g_mon.safety = kSafety[iSafety];
        g_mon.inputBlock = kUsb[iUsb] * 48;
        g_cap.usbMs = kUsb[iUsb];
        g_log.line("settings: safety %d, output block %d, usb %d ms, mode %s", kSafety[iSafety],
                   kBlocks[iBlock], kUsb[iUsb], kModes[g_mon.mode]);
    };
    std::vector<Cab> cabs = listCabs();
    int preset = 0, cab = 0;
    static CabIr ir;
    bool cabWaiting = false;
    std::string cabError;
    auto pickCab = [&](int i) {
        cab = i;
        cabError.clear();
        if (cabs[i].path.empty()) makeCab(i, &ir);
        else if (!loadCab(cabs[i].path.c_str(), &ir, &cabError)) ir = CabIr();
        cabWaiting = true;                  // handed over in the loop, once the audio thread is ready
        g_log.line("cab: %s, %d samples %s", cabs[i].name.c_str(), ir.len, cabError.c_str());
    };
    // Each preset keeps your changes until the app closes.
    static Preset sounds[kGuitarVoices];
    int soundCab[kGuitarVoices];
    for (int i = 0; i < kGuitarVoices; i++) { sounds[i] = kPresets[i]; soundCab[i] = kPresets[i].cab; }
    auto logSound = [&] {
        const float* v = sounds[preset].value;
        g_log.line("sound: %s gate %.0f gain %.0f drive %.1f bass %.0f mid %.0f treble %.0f reverb %.1f level %.0f cab %s bypass %d",
                   sounds[preset].name, v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], cabs[cab].name.c_str(), (int)g_amp.bypass);
    };
    auto pickPreset = [&](int i) { preset = i; g_amp.load(sounds[i]); pickCab(soundCab[i]); logSound(); };
    pickPreset(0);
    int soundRow = 0, setupRow = 0;
    int64_t soundLogAt = 0;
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
    int64_t heldSince = 0;
    int inPeak = 0, outPeak = 0;
    float inLevel = -96, outLevel = -96;
    for (;; s.frame++) {
        uint32_t p = pad.poll();
        int64_t now = Capture::nowUs();
        if (++portAge == 30 && portRc > 0) g_log.line("thread priority: audio 0x%08X", (unsigned)g_audioPrio.load());

        const int rows = s.setup ? 4 : kRows + 1;
        int& row = s.setup ? setupRow : soundRow;
        if (p & ORBIS_PAD_BUTTON_UP) row = (row + rows - 1) % rows;
        if (p & ORBIS_PAD_BUTTON_DOWN) row = (row + 1) % rows;
        int d = p & ORBIS_PAD_BUTTON_RIGHT ? 1 : p & ORBIS_PAD_BUTTON_LEFT ? -1 : 0;
        // Holding left or right repeats.
        uint32_t side = pad.buttons() & (ORBIS_PAD_BUTTON_RIGHT | ORBIS_PAD_BUTTON_LEFT);
        if (!side || d) heldSince = now;
        else if (!s.setup && row < kRows && now - heldSince > 400000) { heldSince += 70000; d = side & ORBIS_PAD_BUTTON_RIGHT ? 1 : -1; }
        bool busy = wantSave || g_cap.recording();
        if (d && busy && s.setup) { s.record = "Wait for the recording to finish"; d = 0; }
        if (d && !s.setup) {
            if (row < kRows) {
                const ParamInfo& k = kParams[row];
                float& v = sounds[preset].value[row];
                v = std::min(k.max, std::max(k.min, v + d * k.step));
                g_amp.set(row, v);
            } else pickCab(soundCab[preset] = (cab + d + (int)cabs.size()) % (int)cabs.size());
            soundLogAt = now + 1500000;
        }
        if (d && s.setup) {
            bool changed = false;
            if (row == 0) changed = step(kSafety, iSafety, d);
            if (row == 1) changed = step(kBlocks, iBlock, d);
            if (row == 2) changed = step(kUsb, iUsb, d);
            if (row == 3) {
                int m = g_mon.mode + d;
                if (m >= 0 && m <= 2) { g_mon.stop(); g_mon.mode = (Monitor::Mode)m; changed = true; }
            }
            if (changed) {
                settings();
                if (row == 1 || row == 3) openPort();
                if (row == 2) { g_cap.request(Capture::IDLE); usbRestart = now + 500000; }
                zeroAt = now + 1500000;  // don't count the restart itself
            }
        }
        if (p & ORBIS_PAD_BUTTON_L1) pickPreset((preset + kGuitarVoices - 1) % kGuitarVoices);
        if (p & ORBIS_PAD_BUTTON_R1) pickPreset((preset + 1) % kGuitarVoices);
        if (p & ORBIS_PAD_BUTTON_OPTIONS) s.setup = !s.setup;
        if (p & ORBIS_PAD_BUTTON_CIRCLE) { g_amp.bypass = !g_amp.bypass; logSound(); }
        if (cabWaiting && g_amp.setCab(ir)) cabWaiting = false;
        if (soundLogAt && now > soundLogAt) { soundLogAt = 0; logSound(); }
        if (usbRestart && now > usbRestart && !g_cap.good()) { usbRestart = 0; g_cap.request(Capture::RUN_B); }
        if (p & ORBIS_PAD_BUTTON_TRIANGLE) { g_mon.muted = !g_mon.muted; g_log.line("muted %d", g_mon.muted.load()); }
        if (p & ORBIS_PAD_BUTTON_SQUARE) {
            if (s.setup) { zero(); g_log.line("counters zeroed"); }
            else { sounds[preset] = kPresets[preset]; soundCab[preset] = kPresets[preset].cab; pickPreset(preset); }
        }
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
        else { s.ok = true; s.status = g_amp.bypass ? "LIVE: amp OFF (dry guitar)" : "LIVE"; }

        s.preset = preset;
        s.bypass = g_amp.bypass;
        s.gateOpen = g_amp.gateGain > 0.5f;
        s.limitDb = 20 * log10f(g_amp.reduction);
        s.row = row;
        s.rows.clear();
        if (s.setup) {
            snprintf(t, sizeof t, "%.1f ms", kSafety[iSafety] / 48.0);
            s.rows.push_back({"Safety buffer", t, "raise if Underruns climbs", -1});
            snprintf(t, sizeof t, "%.1f ms", kBlocks[iBlock] / 48.0);
            s.rows.push_back({"Output block", t, "raise if Late blocks climbs", -1});
            s.rows.push_back({"USB block", std::to_string(kUsb[iUsb]) + " ms", "raise if Input gaps climbs", -1});
            s.rows.push_back({"Output mode", kModes[g_mon.mode], "Fast or Safe if it crackles with no counts", -1});
        } else {
            for (int i = 0; i < kRows; i++) {
                const ParamInfo& k = kParams[i];
                float v = sounds[preset].value[i];
                if (i == P_GATE && v <= k.min) snprintf(t, sizeof t, "Off");
                else if (*k.unit) snprintf(t, sizeof t, i == P_GATE ? "%.0f %s" : "%+.0f %s", v, k.unit);
                else snprintf(t, sizeof t, "%.1f", v);
                s.rows.push_back({k.name, t, "", (v - k.min) / (k.max - k.min)});
            }
            s.rows.push_back({"Cab", cabs[cab].name, cabError, -1});
        }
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
        drawAmp(canvas, s);
        screen.present(canvas);
    }
}
