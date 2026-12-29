// Simulated PS4 input libraries: a cable that sends a 440 Hz tone.
#pragma once
#include <assert.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <deque>
#include "../src/common/capture.h"

static std::atomic<bool> plugged{true};
static bool oldLayout;
[[maybe_unused]] static std::atomic<bool> micPlugged{true};
[[maybe_unused]] static std::atomic<int> micOpens{0};
[[maybe_unused]] static std::atomic<int> micLost{2}, micMost{60};
[[maybe_unused]] static std::atomic<int> lostMs{0};      // missing after every transfer
static double ph;
static int16_t tone() { ph += 440 * 2 * M_PI / 48000; return (int16_t)(8000 * sin(ph)); }

static int plen;
[[maybe_unused]] static int32_t aOpen(int32_t, uint32_t type, uint32_t, uint32_t len, uint32_t freq, uint32_t fmt) {
    if (type != 1) return 0x80260104;
    if (freq != 48000) return 0x80260103;
    if (len > 1024) return 0x80260102;
    if (fmt != 0) return 0x80260106;
    plen = len;
    return 0x30010000;
}
static int64_t due;
[[maybe_unused]] static int32_t aInput(int32_t, void* d) {
    int64_t now = Capture::nowUs(), step = plen * 1000000LL / 48000;
    if (due < now - 100000) due = now;
    due += step;
    if (due > now) usleep(due - now);
    for (int i = 0; i < plen; i++) ((int16_t*)d)[i] = plugged ? tone() : 0;
    return plen;
}
[[maybe_unused]] static int32_t aClose(int32_t) { return 0; }
[[maybe_unused]] static int32_t aSilent(int32_t) { return plugged ? 0 : 1; }

[[maybe_unused]] static int32_t uInit() { return 0; }
[[maybe_unused]] static int32_t uList(void*** l) { static void* devs[3]; int n = 0; devs[n++] = (void*)1; if (micPlugged) devs[n++] = (void*)3; if (plugged) devs[n++] = (void*)2; *l = devs; return n; }
[[maybe_unused]] static int32_t uFree(void**, int32_t) { return 0; }
[[maybe_unused]] static int32_t uDesc(void* d, uint8_t* o) {
    if (d == (void*)3) { o[8] = 0x6d; o[9] = 0x04; o[10] = 0x03; o[11] = 0x0a; } else if (d == (void*)2) { o[8] = 0xba; o[9] = 0x12; o[10] = 0xff; o[11] = 0; } else { o[8] = 0x4c; o[9] = 0x05; }
    return 0;
}
static void* uOpen(uint16_t v, uint16_t p) { if (v == 0x054c) return (void*)8; if (v == 0x046d) { assert(p == 0x0a03); return micPlugged ? (void*)9 : nullptr; } assert(v == 0x12ba && p == 0xff); return plugged ? (void*)7 : nullptr; }
static void uClose(void*) {}
static bool driver = true;
[[maybe_unused]] static int32_t uClaim(void*, int32_t i) { assert(i == 1); return driver ? 0x80240006 : 0; }
[[maybe_unused]] static int32_t uOk2(void*, int32_t) { return 0; }
[[maybe_unused]] static int32_t uDetach(void*, int32_t) { driver = false; return 0; }
[[maybe_unused]] static int32_t uAttach(void*, int32_t) { driver = true; return 0; }
[[maybe_unused]] static int32_t uAlt(void*, int32_t, int32_t) { return 0; }
[[maybe_unused]] static int32_t uCtl(void* h, uint8_t, uint8_t req, uint16_t, uint16_t, uint8_t* d, uint16_t n, uint32_t) { if (req == 6) { assert(h == (void*)8); memset(d, 0x5a, 70); return 70; } return n; }
// Offsets: status, callback, count, packets. Old = FreeBSD 9 libusb.h, new = current libusb.
struct Off { int st, cb, n, d; };
static Off off() { return oldLayout ? Off{24, 40, 72, 76} : Off{16, 32, 56, 60}; }
static void* uAlloc(int32_t n) { return calloc(1, 80 + n * 16); }
static void uFreeT(void* t) { free(t); }
static void uFill(void* tv, void* h, uint8_t, uint8_t* buf, int32_t len, int32_t n, UsbCallback cb, void* user, uint32_t) {
    uint8_t* t = (uint8_t*)tv; Off o = off();
    memcpy(t, &h, 8); memcpy(t + o.st + 4, &len, 4); memcpy(t + o.cb, &cb, 8);
    memcpy(t + o.cb + 8, &user, 8); memcpy(t + o.cb + 16, &buf, 8); memcpy(t + o.n, &n, 4);
}
static void uLens(void* t, uint32_t len) { int32_t n; memcpy(&n, (uint8_t*)t + off().n, 4); for (int i = 0; i < n; i++) memcpy((uint8_t*)t + off().d + i * 12, &len, 4); }
static std::deque<void*> q;
[[maybe_unused]] static int32_t uSubmit(void* t) { int32_t n; memcpy(&n, (uint8_t*)t + off().n, 4); if (n > micMost) return 0x80240002; q.push_back(t); return 0; }
[[maybe_unused]] static int32_t uCancel(void*) { return 0; }
[[maybe_unused]] static int32_t uEvents(UsbTimeval*) {
    if (q.empty()) { usleep(1000); return 0; }
    uint8_t* t = (uint8_t*)q.front(); q.pop_front(); Off o = off();
    int64_t now = Capture::nowUs();
    if (due < now - 100000) due = now;
    uint32_t stride; memcpy(&stride, t + o.d, 4); assert(stride == 96 || stride == 100);
    int32_t packets; memcpy(&packets, t + o.n, 4);
    void* dev; memcpy(&dev, t, 8);
    int lost = dev == (void*)9 ? micLost.load() : lostMs.load();
    if (dev == (void*)9) for (int i = 0; i < lost * 48; i++) tone();
    due += (packets + lost) * 1000;
    if (due > now) usleep(due - now);
    uint8_t* buf; UsbCallback cb;
    memcpy(&buf, t + o.cb + 16, 8); memcpy(&cb, t + o.cb, 8);
    for (int i = 0; i < packets; i++) {
        for (int k = 0; k < 48; k++) ((int16_t*)(buf + i * stride))[k] = tone();
        uint32_t r[2] = {96, 0};
        memcpy(t + o.d + i * 12 + 4, r, 8);
    }
    uint32_t st = (dev == (void*)9 ? micPlugged : plugged) ? 0 : 5;
    memcpy(t + o.st, &st, 4);
    cb(t);
    return 0;
}

// The PS4's microphone system, 16 kHz mono in blocks of 256. Port type 1 can be made to open but stay silent.
[[maybe_unused]] static std::atomic<bool> micOneSilent{true};
[[maybe_unused]] static std::atomic<int> micPort{-1};
[[maybe_unused]] static int32_t mOpen(int32_t, uint32_t type, uint32_t, uint32_t len, uint32_t freq, uint32_t fmt) { assert(freq == 16000 && len == 256 && fmt == 0); micOpens++; micPort = type; return 0x30000007; }
[[maybe_unused]] static int32_t mHq(int32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) { return 0x80260106; }
[[maybe_unused]] static int32_t mInput(int32_t, void* d) {
    static int64_t next; static double p; int16_t* s = (int16_t*)d;
    int64_t now = Capture::nowUs();
    if (next < now - 100000) next = now;
    next += 16000; if (next > now) usleep(next - now);
    for (int i = 0; i < 256; i++) { p += 440 * 2 * M_PI / 16000; s[i] = micPort == 1 && micOneSilent ? 0 : (int16_t)(8000 * sin(p)); }
    return 256;
}
