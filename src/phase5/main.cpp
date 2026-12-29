// Couch Studio (phase 5): the four-track recorder with a timeline. PS4-only parts; the controls are in app.cpp and the recorder in src/recorder.
#include <orbis/AudioOut.h>
#include <orbis/SystemService.h>
#include <orbis/UserService.h>
#include <stdio.h>
#include <time.h>
#include "../common/capture.h"
#include "../common/log.h"
#include "../common/monitor.h"
#include "../common/ps4_inputs.h"
#include "../common/ps4_platform.h"
#include "app.h"

#define SAME(a, b) ((uint32_t)(a) == (uint32_t)(b))
using namespace studio;
static_assert(SAME(B_L2, ORBIS_PAD_BUTTON_L2) && SAME(B_R2, ORBIS_PAD_BUTTON_R2) && SAME(B_L3, ORBIS_PAD_BUTTON_L3) && SAME(B_R3, ORBIS_PAD_BUTTON_R3) && SAME(B_OPTIONS, ORBIS_PAD_BUTTON_OPTIONS) && SAME(B_UP, ORBIS_PAD_BUTTON_UP) && SAME(B_RIGHT, ORBIS_PAD_BUTTON_RIGHT) &&
              SAME(B_DOWN, ORBIS_PAD_BUTTON_DOWN) && SAME(B_LEFT, ORBIS_PAD_BUTTON_LEFT) && SAME(B_L1, ORBIS_PAD_BUTTON_L1) &&
              SAME(B_R1, ORBIS_PAD_BUTTON_R1) && SAME(B_TRIANGLE, ORBIS_PAD_BUTTON_TRIANGLE) && SAME(B_CIRCLE, ORBIS_PAD_BUTTON_CIRCLE) &&
              SAME(B_CROSS, ORBIS_PAD_BUTTON_CROSS) && SAME(B_SQUARE, ORBIS_PAD_BUTTON_SQUARE) && SAME(B_TOUCH, ORBIS_PAD_BUTTON_TOUCH_PAD), "button values");

static int32_t outOpen(uint32_t frames) {
    // The system user, port and format are those of the OpenOrbis audio-wav sample, which also treats 0 as a failure.
    int32_t h = sceAudioOutOpen(ORBIS_USER_SERVICE_USER_ID_SYSTEM, ORBIS_AUDIO_OUT_PORT_TYPE_MAIN, 0, frames, 48000,
                                ORBIS_AUDIO_OUT_PARAM_FORMAT_S16_STEREO);
    return h == 0 ? -1 : h;
}

// 0x100 is the most urgent (OpenOrbis user.h). Stay a little below it.
static void audioPrio() { scePthreadSetprio(scePthreadSelf(), ORBIS_KERNEL_PRIO_FIFO_HIGHEST + 20); }
static void usbPrio() { scePthreadSetprio(scePthreadSelf(), ORBIS_KERNEL_PRIO_FIFO_HIGHEST + 10); }

static Amp g_amp;
static Session g_session(g_amp);
static App g_app(g_amp, g_session);

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    bool logOk = g_log.open("studio");
    g_log.line("Couch Studio, built " __DATE__ " " __TIME__);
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
    g_app.ui.message = "Starting";
    drawUi(canvas, g_app.ui);
    screen.present(canvas);

    loadInputApis(false);
    g_log.line("sceAudioOutInit = 0x%08X", (unsigned)sceAudioOutInit());
    g_mon.out = {outOpen, sceAudioOutOutput, sceAudioOutClose};
    g_mon.onThread = audioPrio;
    g_mon.effect = [](const float* in, float* l, float* r, int n) { g_session.process(in, l, r, n); };
    g_mon.effectMs = Amp::latencyMs();
    g_cap.onRunB = usbPrio;
    g_cap.loadAudioIn = loadAudioInApi;
    sceUserServiceGetInitialUser(&g_cap.userId);
    g_cap.sink = [](const int16_t* p, int n, int ch) { g_mon.push(p, n, ch); };
    g_session.startThread();
    g_cap.start();
    g_app.start(g_log.base);

    const int64_t clock0 = Capture::nowUs();
    const time_t wall0 = time(nullptr);
    bool clockChecked = false;
    for (;;) {
        uint32_t pressed = pad.poll();
        g_app.tick(pressed, pad.buttons(), Capture::nowUs());
        if (!clockChecked && time(nullptr) - wall0 >= 20) {
            clockChecked = true;
            g_log.line("clock check: app clock runs at %.2f of real time", (Capture::nowUs() - clock0) / 1e6 / (double)(time(nullptr) - wall0));
        }
        drawUi(canvas, g_app.ui);
        screen.present(canvas);
    }
}
