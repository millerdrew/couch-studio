// Usage: test_capture <a|b-new|b-old> <output folder>. The three parts are independent; run them in parallel
// with tests/run.sh.
// PC test with simulated PS4 libraries. Proves the app's logic, not PS4 behaviour.
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <deque>
#include "../src/common/log.h"
#include "../src/common/capture.h"
#include "fake_usb.h"

static void waitFor(bool (*f)(), int sec, const char* what) {
    for (int i = 0; i < sec * 100; i++) { if (f()) return; usleep(10000); }
    printf("TIMEOUT: %s\n", what); exit(1);
}
static void recordAndCheck() {
    assert(g_cap.startRecording());
    assert(!g_cap.startRecording());
    std::string r;
    while (!g_cap.finishRecording(&r)) usleep(10000);
    assert(r.compare(0, 6, "Saved ") == 0);
    FILE* f = fopen(r.c_str() + 6, "rb"); assert(f);
    uint8_t h[44]; assert(fread(h, 1, 44, f) == 44);
    static int16_t s[480000]; assert(fread(s, 2, 480000, f) == 480000 && fgetc(f) == EOF); fclose(f);
    uint32_t rate; memcpy(&rate, h + 24, 4); assert(rate == 48000 && h[22] == 1);
    int rises = 0, jump = 0;
    for (int i = 1; i < 480000; i++) { rises += s[i - 1] < 0 && s[i] >= 0; jump = std::max(jump, abs(s[i] - s[i - 1])); }
    printf("  tone %.1f Hz, largest step %d\n", rises / 10.0, jump);
    assert(abs(rises - 4400) <= 2 && jump < 600);  // right pitch, no gaps
}

int main(int argc, char** argv) {
    assert(argc == 3);
    std::string part = argv[1];
    g_log.base = argv[2];
    g_cap.ain = {aOpen, aOpen, aInput, aClose, aSilent};
    g_cap.usb = {uInit, uList, uFree, uDesc, uOpen, uClose, uClaim, uOk2, uOk2, uDetach, uAttach, uAlt, uCtl,
                 uAlloc, uFreeT, uFill, uLens, uSubmit, uCancel, uEvents};
    g_cap.ainOk = g_cap.usbOk = true;

    uint8_t junk[128] = {}; IsoLayout l;
    assert(!findIsoLayout(junk, (UsbCallback)1, junk, junk, 8, 100, &l));
    assert(pickRate(48000, 47990) == 48000 && pickRate(48000, 16010) == 16000 && pickRate(48000, 30000) == 48000);
    IdentityCheck id;
    id.update(true, true, 0); id.update(false, true, 1); id.update(false, false, 5); assert(id.state == IdentityCheck::REPLUG);
    id.update(true, true, 6); assert(id.state == IdentityCheck::VERIFIED);
    id.reset(); id.update(true, true, 0); id.update(false, true, 1); id.update(false, true, 5); assert(id.state == IdentityCheck::WRONG_SOURCE);

    g_cap.start();
    if (part == "a") {
        g_cap.request(Capture::SCAN_A);
        waitFor([] { return g_cap.good(); }, 30, "route A capture");
        recordAndCheck();
        plugged = false; waitFor([] { return g_cap.cable == 0; }, 5, "unplug seen");
        plugged = true;  waitFor([] { return g_cap.cable == 1; }, 5, "replug seen");
    } else {
        oldLayout = part == "b-old";
        g_cap.request(Capture::RUN_B);
        waitFor([] { return g_cap.good(); }, 5, "route B capture");
        recordAndCheck();
        plugged = false; waitFor([] { return g_cap.cable == 0; }, 5, "route B unplug");
        plugged = true;  waitFor([] { return g_cap.good(); }, 8, "route B recovery");
        g_cap.request(Capture::IDLE);
        waitFor([] { return !g_cap.good(); }, 5, "route B stop");
        usleep(500000);
        assert(driver);  // cable handed back
    }
    puts("PASSED");
    fflush(stdout);
    _exit(0);
}
