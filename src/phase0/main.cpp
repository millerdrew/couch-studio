// Phase 0: proves that install, launch, screen, controller and logging work.
// SQUARE also loads the two candidate input libraries and looks up their functions.
// It does not open an audio port or touch a USB device; that is Phase 1.
#include <orbis/SystemService.h>
#include <orbis/Sysmodule.h>
#include <stdio.h>
#include <string.h>
#include "../common/log.h"
#include "../common/ps4_platform.h"
#include "screen.h"

static std::string probe(const char* file, int32_t sysmoduleRc, const char* const* names, int count) {
    g_log.line("%s: sysmodule load rc=0x%08X", file, (unsigned)sysmoduleRc);
    // LoadStartModule on a loaded library is expected to return its handle (unverified on 9.03).
    static const char* dirs[] = {"/system/common/lib/", "/system/priv/lib/", ""};
    int32_t h = -1;
    for (const char* d : dirs) {
        std::string p = std::string(d) + file;
        h = (int32_t)sceKernelLoadStartModule(p.c_str(), 0, nullptr, 0, nullptr, nullptr);
        g_log.line("  load %s = 0x%08X", p.c_str(), (unsigned)h);
        if (h >= 0) break;
    }
    char out[96];
    if (h < 0) {
        snprintf(out, sizeof out, "FAILED to load, 0x%08X", (unsigned)h);
        return out;
    }
    int found = 0;
    for (int i = 0; i < count; i++) {
        void* fn = nullptr;
        int32_t rc = sceKernelDlsym(h, names[i], &fn);
        if (rc == 0 && fn) found++;
        else g_log.line("  %s missing, rc=0x%08X", names[i], (unsigned)rc);
    }
    snprintf(out, sizeof out, "%s: loaded, %d of %d functions found", found == count ? "OK" : "PARTIAL", found, count);
    g_log.line("  %s", out);
    return out;
}

static void probeAll(HelloState& s) {
    static const char* const ain[] = {"sceAudioInOpen", "sceAudioInHqOpen", "sceAudioInInput",
        "sceAudioInClose", "sceAudioInGetSilentState"};
    static const char* const usb[] = {"sceUsbdInit", "sceUsbdGetDeviceList", "sceUsbdGetDeviceDescriptor",
        "sceUsbdOpen", "sceUsbdClaimInterface", "sceUsbdDetachKernelDriver", "sceUsbdSetInterfaceAltSetting",
        "sceUsbdControlTransfer", "sceUsbdAllocTransfer", "sceUsbdFillIsoTransfer", "sceUsbdSetIsoPacketLengths",
        "sceUsbdSubmitTransfer", "sceUsbdHandleEventsTimeout"};
    s.audioIn = probe("libSceAudioIn.sprx",
        (int32_t)sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_AUDIOIN), ain, sizeof ain / sizeof *ain);
    s.usbd = probe("libSceUsbd.sprx", sceSysmoduleLoadModule(ORBIS_SYSMODULE_USBD), usb, sizeof usb / sizeof *usb);
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    HelloState s;
    bool logOk = g_log.open("phase0");
    g_log.line("Couch Recorder phase 0, built " __DATE__ " " __TIME__);
    s.logPath = g_log.path;
    s.logError = g_log.openErrors;
    if (!logOk || !s.logError.empty()) g_log.line("log locations that failed: %s", s.logError.c_str());

    OrbisKernelSwVersion v;
    memset(&v, 0, sizeof v);
    v.Size = sizeof v;
    int32_t rc = sceKernelGetSystemSwVersion(&v);
    v.VersionString[sizeof v.VersionString - 1] = 0;
    char sys[128];
    snprintf(sys, sizeof sys, "firmware %s (rc 0x%X)   PS4 Pro: %s", v.VersionString, (unsigned)rc,
             sceKernelIsNeoMode() ? "yes" : "no");
    s.system = sys;
    g_log.line("%s", sys);

    static Canvas canvas;
    if (!canvas.loadFont("/app0/assets/fonts/Gontserrat-Regular.ttf")) g_log.line("FONT LOAD FAILED: screen will have no text");
    static Screen screen;
    rc = screen.init();
    g_log.line("screen init rc=0x%08X %s", (unsigned)rc, screen.failedCall);
    if (rc < 0) for (;;) sceKernelUsleep(1000000);
    static Pad pad;
    rc = pad.init();
    g_log.line("controller open = 0x%08X", (unsigned)rc);
    rc = sceSystemServiceHideSplashScreen();
    g_log.line("hide splash rc=0x%08X", (unsigned)rc);

    bool wasConnected = false, flipErrorLogged = false;
    for (;; s.frame++) {
        uint32_t pressed = pad.poll();
        if (pad.connected != wasConnected) {
            wasConnected = pad.connected;
            g_log.line("controller %s", wasConnected ? "connected" : "disconnected");
        }
        s.padOk = pad.connected;
        char b[80];
        if (pad.handle < 0) snprintf(b, sizeof b, "FAILED 0x%08X", (unsigned)pad.handle);
        else if (pad.readRc < 0) snprintf(b, sizeof b, "read error 0x%08X", (unsigned)pad.readRc);
        else snprintf(b, sizeof b, "%s", pad.connected ? "OK: connected" : "not connected");
        s.pad = b;
        if (pressed & ORBIS_PAD_BUTTON_CROSS) g_log.line("X press %d", ++s.presses);
        if (pressed & ORBIS_PAD_BUTTON_SQUARE) probeAll(s);
        s.recent = g_log.recent;
        drawHello(canvas, s);
        rc = screen.present(canvas);
        if (rc < 0 && !flipErrorLogged) { flipErrorLogged = true; g_log.line("flip failed 0x%08X", (unsigned)rc); }
    }
}
