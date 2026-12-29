// Phase 1: proves whether the Real Tone cable can be captured, and by which route.
#include <orbis/SystemService.h>
#include <orbis/UserService.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "../common/log.h"
#include "../common/ps4_inputs.h"
#include "../common/ps4_platform.h"
#include "../common/capture.h"
#include "screen.h"

static float toDb(int peak) { return peak > 0 ? 20 * log10f(peak / 32768.0f) : -96; }

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    bool logOk = g_log.open("phase1");
    g_log.line("Couch Recorder phase 1, built " __DATE__ " " __TIME__);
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
    sceUserServiceGetInitialUser(&g_cap.userId);

    ProofState s;
    s.record = "press X once the meter moves";
    s.status = "Loading libraries";
    drawProof(canvas, s);
    screen.present(canvas);
    loadInputApis(true);
    g_cap.start();
    g_cap.request(Capture::SCAN_A);

    IdentityCheck id;
    int idState = -1;
    Capture::Route lastRoute = Capture::IDLE;
    float level = -96, hold = -96;
    int64_t holdUs = 0, lastLevelLog = 0;
    int secondPeak = 0;
    for (;; s.frame++) {
        uint32_t p = pad.poll();
        int64_t now = Capture::nowUs();
        if (p & ORBIS_PAD_BUTTON_CROSS) {
            if (g_cap.startRecording()) g_log.line("Recording started");
            else if (!g_cap.recording()) s.record = "nothing is capturing yet";
        }
        if (!g_cap.recording()) {
            if (p & ORBIS_PAD_BUTTON_TRIANGLE) { g_log.line("TRIANGLE: scan route A"); g_cap.request(Capture::SCAN_A); }
            if (p & ORBIS_PAD_BUTTON_CIRCLE) {
                g_log.line("CIRCLE: route B");
                if (g_cap.wanted() == Capture::RUN_B) { g_cap.request(Capture::IDLE); sceKernelUsleep(300000); }
                g_cap.request(Capture::RUN_B);
            }
        }
        Capture::Route r = g_cap.wanted();
        if (r != lastRoute) { id.reset(); lastRoute = r; }
        std::string saved;
        if (g_cap.finishRecording(&saved)) s.record = saved;

        int pk = g_cap.peak.exchange(0);
        if (pk > secondPeak) secondPeak = pk;
        float db = toDb(pk);
        level = db > level ? db : level - 1.2f;
        if (level < -96) level = -96;
        if (db >= hold || now - holdUs > 1500000) { hold = db; holdUs = now; }
        s.levelDb = level;
        s.holdDb = hold;
        bool signal = now - g_cap.lastSignalUs < 500000;
        int cable = g_cap.cable;
        s.cableOk = cable == 1;
        s.cable = cable == 1 ? "yes (12ba:00ff)" : cable == 0 ? "NOT FOUND" : "unknown";
        s.route = r == Capture::RUN_B ? "B: direct USB" : r == Capture::IDLE ? "none" : "A: system audio";
        s.status = g_cap.status();
        s.statusOk = g_cap.good();
        int64_t quiet = now - g_cap.lastBlockUs;
        if (g_cap.good() && g_cap.lastBlockUs && quiet > 3000000) {
            s.status = "STUCK: no data for " + std::to_string(quiet / 1000000) + " s. Note this and close the app.";
            s.statusOk = false;
        }
        int hz = g_cap.good() ? g_cap.measuredRate() : 0;
        s.rate = hz ? std::to_string(hz) + " Hz measured, " + std::to_string(g_cap.readErrors + g_cap.usbPacketErrors) + " errors" : "-";
        if (r == Capture::RUN_B) {
            s.identity = g_cap.good() ? "VERIFIED: opened by the cable's own USB ID" : "waiting for route B";
            s.identityState = g_cap.good();
        } else {
            if (r == Capture::RUN_A && cable >= 0) id.update(cable == 1, signal, now / 1e6);
            s.identity = r == Capture::RUN_A ? id.text() : "after the scan";
            s.identityState = id.state == IdentityCheck::VERIFIED ? 1 : id.state == IdentityCheck::WRONG_SOURCE ? 2 : 0;
            if (id.state != idState) { idState = id.state; g_log.line("Source check: %s", id.text()); }
        }
        s.recording = g_cap.recording();
        if (s.recording) s.record = "Recording " + std::to_string((int)g_cap.recordedSeconds()) + " of 10 seconds";
        if (now - lastLevelLog > 5000000 && g_cap.good()) {
            lastLevelLog = now;
            g_log.line("level: 5 s peak %d (%.0f dBFS), %d Hz, cable %d", secondPeak, toDb(secondPeak), hz, cable);
            secondPeak = 0;
        }
        s.recent = g_log.snapshot();
        drawProof(canvas, s);
        screen.present(canvas);
    }
}
