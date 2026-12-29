#include "capture.h"
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "log.h"
#ifdef COUCH_PS4
#include <orbis/libkernel.h>
#endif

Capture g_cap;

// The cable: published lsusb dump (see README). The microphone: read from the owner's own on the PS4, 2026-12-28.
const InputDevice kInputs[INPUT_COUNT] = {{"Guitar cable", 0x12ba, 0x00ff, 10, 100}, {"Microphone", 0x046d, 0x0a03, 8, 96}};
static const InputDevice* known(int vid, int pid) {
    for (auto& d : kInputs) if (d.vid == vid && d.pid == pid) return &d;
    return nullptr;
}
// From the published lsusb dump of this cable (see README).
static const int AUDIO_IF = 1, AUDIO_ALT = 1;
static const uint8_t AUDIO_EP = 0x82;

// Not clock_gettime(CLOCK_MONOTONIC) on the PS4: the toolchain's time.h has Linux numbers, and 1 is
// CPU time there (CLOCK_VIRTUAL). Phase 1's rates read about 2.5 times too high because of it.
int64_t Capture::nowUs() {
#ifdef COUCH_PS4
    return (int64_t)sceKernelGetProcessTime();
#else
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000;
#endif
}

void Capture::setStatus(const std::string& s) { std::lock_guard<std::mutex> l(statusLock); statusText = s; }
std::string Capture::status() { std::lock_guard<std::mutex> l(statusLock); return statusText; }

// ---------- shared by both routes ----------

void Capture::begin(int r, int ch) {
    rate = r; channels = ch; frames = 0; firstUs = 0;
}

void Capture::process(const int16_t* s, int n) {
    int64_t now = nowUs();
    int ch = channels, pk = 0;
    if (Sink f = sink) f(s, n, ch);
    for (int i = 0; i < n * ch; i++) { int a = abs((int)s[i]); if (a > pk) pk = a; }
    int old = peak;
    while (pk > old && !peak.compare_exchange_weak(old, pk)) {}
    if (pk) lastSignalUs = now;
    lastBlockUs = now;
    if (!firstUs) firstUs = now;
    else frames += n;
    if (recState == 1) {
        int pos = recPos, room = kRecFrames - pos, target = rate * 10 - pos;
        int take = n < room ? n : room;
        if (take > target) take = target;
        if (take > 0) memcpy(rec + pos * ch, s, take * ch * 2);
        if (pos == 0) { recT0 = now; recT0Frames = take; }
        recT1 = now;
        recPos = pos + take;
        if (take < n || pos + take >= rate * 10 || pos + take >= kRecFrames) recState = 2;
    }
}

int Capture::measuredRate() const {
    int64_t t0 = firstUs, dt = lastBlockUs - t0;
    return t0 && dt > 500000 ? (int)(frames * 1000000 / dt) : 0;
}

bool Capture::startRecording() {
    if (!capturing || recState != 0) return false;
    recPos = 0;
    recStart = nowUs();
    recState = 1;
    return true;
}

float Capture::recordedSeconds() const { return rate ? (float)recPos / rate : 0; }

int pickRate(int nominal, int measured) {
    static const int std_[] = {8000, 11025, 16000, 22050, 32000, 44100, 48000};
    if (measured <= 0 || abs(measured - nominal) <= nominal * 3 / 100) return nominal;
    for (int r : std_) if (abs(measured - r) <= r * 3 / 100) return r;
    return nominal;
}

bool writeWav(const char* path, const int16_t* s, int n, int ch, int rate) {
    FILE* f = fopen(path, "wb");
    if (!f) return false;
    uint32_t bytes = (uint32_t)n * ch * 2, riff = 36 + bytes, sixteen = 16, sr = rate, br = rate * ch * 2;
    uint16_t pcm = 1, c = ch, align = ch * 2, bits = 16;
    fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f); fwrite(&sixteen, 4, 1, f);
    fwrite(&pcm, 2, 1, f); fwrite(&c, 2, 1, f); fwrite(&sr, 4, 1, f); fwrite(&br, 4, 1, f);
    fwrite(&align, 2, 1, f); fwrite(&bits, 2, 1, f); fwrite("data", 1, 4, f); fwrite(&bytes, 4, 1, f);
    bool ok = fwrite(s, 1, bytes, f) == bytes;
    return fclose(f) == 0 && ok;
}

bool Capture::finishRecording(std::string* result) {
    bool partial = false;
    if (recState == 1 && nowUs() - recStart > 14000000) {  // the input stalled
        int one = 1;
        partial = recState.compare_exchange_strong(one, 2);
        usleep(100000);                                    // let a block in progress finish
    }
    if (recState != 2) return false;
    int n = recPos, ch = channels, nominal = rate;
    int measured = recT1 > recT0 ? (int)((int64_t)(n - recT0Frames) * 1000000 / (recT1 - recT0)) : 0;
    int use = pickRate(nominal, measured), pk = 0;
    for (int i = 0; i < n * ch; i++) if (abs((int)rec[i]) > pk) pk = abs((int)rec[i]);
    char when[32], path[256], msg[400];
    time_t t = time(nullptr);
    struct tm tm;
    gmtime_r(&t, &tm);
    strftime(when, sizeof when, "%Y%m%d-%H%M%S", &tm);
    std::string dir = g_log.base + "/recordings";
    mkdir(dir.c_str(), 0777);
    snprintf(path, sizeof path, "%s/%s-%c-%s%s.wav", dir.c_str(), filePrefix, want == RUN_B ? 'B' : 'A', when, partial ? "-partial" : "");
    if (n == 0) snprintf(msg, sizeof msg, "RECORDING FAILED: no samples arrived");
    else if (!writeWav(path, rec, n, ch, use)) snprintf(msg, sizeof msg, "SAVE FAILED errno %d (%s) %s", errno, strerror(errno), path);
    else snprintf(msg, sizeof msg, "Saved %s", path);
    g_log.line("%s", msg);
    g_log.line("  %d frames, %d ch, WAV rate %d, measured %d Hz, peak %d of 32768%s", n, ch, use, measured, pk,
               pk == 0 ? "  ALL SILENT" : "");
    if (measured && abs(measured - use) > use * 3 / 100) g_log.line("  WARNING: arrival rate does not match; samples may be missing");
    *result = msg;
    recState = 0;
    return true;
}

// ---------- USB device list ----------

bool Capture::enumerate(bool logAll) {
    void** list = nullptr;
    int32_t n = usb.getDeviceList(&list);
    if (logAll || n < 0) g_log.line("USB device list: 0x%08X (%d devices)", (unsigned)n, n < 0 ? 0 : n);
    if (n < 0 || !list) { cable = -1; return false; }
    const InputDevice& in = kInputs[input];
    bool found = false;
    int seen[INPUT_COUNT] = {};
    for (int i = 0; i < n; i++) {
        uint8_t d[64] = {};
        int32_t rc = usb.getDeviceDescriptor(list[i], d);
        int vid = d[8] | d[9] << 8, pid = d[10] | d[11] << 8;
        const InputDevice* k = known(vid, pid);
        if (rc >= 0 && k == &in) found = true;
        if (rc >= 0 && k) seen[k - kInputs] = 1;
        if (logAll) g_log.line("  USB %d: %04x:%04x class %02x rc 0x%X  %s", i, vid, pid, d[4], (unsigned)rc,
                               k ? k->name : "");
    }
    usb.freeDeviceList(list, 1);
    for (int i = 0; i < INPUT_COUNT; i++) present[i] = seen[i];
    bool changed = n != deviceCount;
    deviceCount = n;
    if (changed && !logAll) { g_log.line("USB devices changed"); return enumerate(true); }
    int was = cable.exchange(found);
    if (was != (int)found) {
        g_log.line("%s %s", in.name, found ? "PRESENT on USB" : "NOT on USB");
        if (!logAll && was >= 0) enumerate(true);
    }
    return found;
}

// Reads descriptors only, with the control transfer already proven on the cable. Shows what a microphone supports.
void Capture::describe() {
    void** list = nullptr;
    int32_t n = usb.getDeviceList(&list);
    if (n <= 0 || !list) return;
    for (int i = 0; i < n && i < 16; i++) {
        uint8_t d[64] = {};
        if (usb.getDeviceDescriptor(list[i], d) < 0) continue;
        uint16_t vid = d[8] | d[9] << 8, pid = d[10] | d[11] << 8;
        if (known(vid, pid) || d[4] == 9) continue;              // 9 is a hub
        void* h = usb.openVidPid(vid, pid);
        if (!h) { g_log.line("USB %04x:%04x cannot be opened", vid, pid); continue; }
        uint8_t c[512] = {};
        int32_t rc = usb.control(h, 0x80, 6, 0x0200, 0, c, sizeof c, 500);
        g_log.line("USB %04x:%04x configuration: rc 0x%X", vid, pid, (unsigned)rc);
        int len = rc > 0 && rc < (int)sizeof c ? rc : rc > 0 ? (int)sizeof c : 0;
        for (int at = 0; at < len; at += 32) {
            char hex[70] = "";
            for (int k = 0; k < 32 && at + k < len; k++) snprintf(hex + k * 2, 3, "%02x", c[at + k]);
            g_log.line("  +%03x %s", at, hex);
        }
        usb.close(h);
    }
    usb.freeDeviceList(list, 1);
}

void Capture::watch() {
    for (bool first = true;; first = false) {
        if (usbLock.try_lock()) {
            int was = deviceCount;
            enumerate(first);
            if (!first && deviceCount > was) describe();
            usbLock.unlock();
        }                                                       // route B holds the lock while it streams
        usleep(700000);
    }
}

// ---------- route A ----------

std::string Capture::describe(const Config& c) {
    char b[128];
    snprintf(b, sizeof b, "%s type %u, %u Hz, %u frames, %s", c.hq ? "HqOpen" : "Open", c.type, c.freq, c.len,
             c.fmt == FMT_S16_MONO ? "mono" : "stereo");
    return b;
}

int32_t Capture::openPort(const Config& c) {
    return (c.hq ? ain.hqOpen : ain.open)(userId, c.type, 0, c.len, c.freq, c.fmt);
}

Capture::Probe Capture::probe(int32_t h, const Config& c) {
    Probe p;
    int ch = c.fmt == FMT_S16_STEREO ? 2 : 1;
    int64_t start = nowUs(), first = 0, last = 0, got = 0;
    while (nowUs() - start < 300000) {
        memset(block, 0, sizeof block);
        int64_t t = nowUs();
        int32_t rc = ain.input(h, block);
        lastBlockUs = last = nowUs();
        if (!p.blocks) p.firstRc = rc;
        p.lastRc = rc;
        p.blocks++;
        if (rc < 0) { if (++p.errors >= 5) break; usleep(2000); continue; }
        int n = rc > 0 && rc <= (int)c.len ? rc : c.len;
        const int16_t* s = (const int16_t*)block;
        for (int i = 0; i < n * ch; i++) if (abs((int)s[i]) > p.peak) p.peak = abs((int)s[i]);
        if (!first) first = last; else got += n;
        if (last - t < 100) usleep(1000);  // the call did not block; avoid spinning
    }
    if (first && last > first) p.rate = (int)(got * 1000000 / (last - first));
    p.silent = ain.silentState ? ain.silentState(h) : 0;
    return p;
}

bool Capture::scanA() {
    static const uint32_t types[] = {1, 0, 5, 2, 3, 4}, freqs[] = {48000, 44100, 32000, 16000};
    static const uint32_t fmts[] = {FMT_S16_MONO, FMT_S16_STEREO}, lens[] = {64, 128, 480, 512, 1024, 2048};
    haveBest = false;
    int bestScore = -1, opened = 0, tried = 0;
    auto attempt = [&](const Config& c, bool lengthTest) {
        setStatus("Scanning: " + describe(c) + "   (keep strumming)");
        tried++;
        int32_t h = openPort(c);
        if (h < 0) { g_log.line("%s = 0x%08X", describe(c).c_str(), (unsigned)h); return false; }
        opened++;
        Probe p = probe(h, c);
        int32_t rc = ain.close(h);
        g_log.line("%s = OPEN 0x%08X", describe(c).c_str(), (unsigned)h);
        g_log.line("  peak %d, %d Hz measured, %d reads, %d errors, rc first 0x%X last 0x%X, silent 0x%X, close 0x%X",
                   p.peak, p.rate, p.blocks, p.errors, (unsigned)p.firstRc, (unsigned)p.lastRc, (unsigned)p.silent, (unsigned)rc);
        if (lengthTest) return true;
        int score = (p.peak ? 1000 : 0) + (p.errors ? 0 : 500) + (c.freq == 48000 ? 100 : c.freq / 1000) +
                    (c.type == 1 ? 10 : 0) + (c.fmt == FMT_S16_MONO ? 5 : 0);
        if (score > bestScore) { bestScore = score; best = c; haveBest = true; }
        return true;
    };
    g_log.line("Route A scan, user 0x%X. Controller headset must be unplugged.", (unsigned)userId);
    for (int hq = 0; hq < 2; hq++)
        for (uint32_t type : types) for (uint32_t freq : freqs) for (uint32_t fmt : fmts) {
            if (want != SCAN_A) return false;
            if (hq && !ain.hqOpen) continue;
            Config c;
            c.hq = hq; c.type = type; c.freq = freq; c.fmt = fmt;
            attempt(c, false);
        }
    if (haveBest)
        for (uint32_t len : lens) {
            if (want != SCAN_A) return false;
            Config c = best;
            c.len = len;
            attempt(c, true);
        }
    g_log.line("Route A scan done: %d of %d opened. Best: %s%s", opened, tried, haveBest ? describe(best).c_str() : "none",
               haveBest && bestScore < 1000 ? "  (but it was SILENT)" : "");
    return haveBest;
}

void Capture::runA() {
    int32_t lastRc = 0;
    while (want == RUN_A) {
        int32_t h = openPort(best);
        if (h < 0) {
            if (h != lastRc) g_log.line("Route A open failed 0x%08X, retrying", (unsigned)h);
            lastRc = h;
            char b[64];
            snprintf(b, sizeof b, "Port open failed 0x%08X, retrying", (unsigned)h);
            setStatus(b);
            usleep(1000000);
            continue;
        }
        lastRc = 0;
        g_log.line("Route A capturing: %s", describe(best).c_str());
        setStatus("Capturing: " + describe(best));
        begin(best.freq, best.fmt == FMT_S16_STEREO ? 2 : 1);
        int bad = 0;
        int32_t rc = 0;
        capturing = true;
        while (want == RUN_A && bad < 20) {
            memset(block, 0, best.len * 4);
            int64_t t = nowUs();
            rc = ain.input(h, block);
            if (rc < 0) { bad++; readErrors++; usleep(5000); continue; }
            bad = 0;
            process((const int16_t*)block, rc > 0 && rc <= (int)best.len ? rc : (int)best.len);
            if (nowUs() - t < 100) usleep(1000);
        }
        capturing = false;
        int32_t silent = ain.silentState ? ain.silentState(h) : 0;
        ain.close(h);
        if (bad) {
            g_log.line("Route A reads failing: 0x%08X, silent state 0x%X; reopening", (unsigned)rc, (unsigned)silent);
            usleep(1000000);
        }
    }
}

// ---------- route B ----------

bool findIsoLayout(const uint8_t* t, UsbCallback cb, void* user, const uint8_t* buf, int packets, int packetLen, IsoLayout* out) {
    auto u32 = [&](int o) { uint32_t v; memcpy(&v, t + o, 4); return v; };
    auto ptr = [&](int o) { uint64_t v; memcpy(&v, t + o, 8); return v; };
    for (int o = 16; o <= 48; o += 8) {
        if (ptr(o) != (uint64_t)(uintptr_t)cb || ptr(o + 8) != (uint64_t)(uintptr_t)user ||
            ptr(o + 16) != (uint64_t)(uintptr_t)buf || u32(o - 12) != (uint32_t)(packets * packetLen)) continue;
        for (int n = o + 24; n <= o + 40; n += 4) {
            if (u32(n) != (uint32_t)packets) continue;
            for (int d = n + 4; d <= n + 8; d += 4)
                for (int stride : {12, 16})
                    if (u32(d) == (uint32_t)packetLen && u32(d + stride) == (uint32_t)packetLen) {
                        *out = {o - 16, d, stride};
                        return true;
                    }
        }
    }
    return false;
}

void Capture::isoDone(void* tp) {
    Capture& c = g_cap;
    uint8_t* t = (uint8_t*)tp;
    // FreeBSD's libusb keeps two transfers in the hardware, so a longer gap than that lost samples.
    int64_t now = nowUs();
    if (c.lastIsoUs && now - c.lastIsoUs > c.pkts * 2000 + 1000) c.usbLate++;
    c.lastIsoUs = now;
    uint8_t* buf;
    memcpy(&buf, t + c.layout.status + 32, 8);  // status, length, actual, callback, user, buffer
    uint32_t status;
    memcpy(&status, t + c.layout.status, 4);
    if (status == 0) {
        for (int i = 0; i < c.pkts; i++) {
            uint32_t d[3];
            memcpy(d, t + c.layout.desc + i * c.layout.stride, 12);
            if (d[2] != 0 || d[1] > (uint32_t)c.packetLen) { c.usbPacketErrors++; continue; }
            if (d[1] >= 2) c.process((const int16_t*)(buf + i * c.packetLen), d[1] / 2);
        }
    } else c.usbPacketErrors++;
    // 3 cancelled, 5 no device
    if (c.stopIso || status == 3 || status == 5 || c.usb.submit(tp) < 0) c.inflight--;
}

void Capture::logCableControls(void* h) {
    const uint16_t unit = kInputs[input].featureUnit << 8;
    uint8_t d[4] = {};
    int32_t rc = usb.control(h, 0xA1, 0x81, 0x0100, unit, d, 1, 500);
    g_log.line("  input mute: rc 0x%X value %d", (unsigned)rc, d[0]);
    if (rc == 1 && d[0]) {
        d[0] = 0;
        rc = usb.control(h, 0x21, 0x01, 0x0100, unit, d, 1, 500);
        g_log.line("  unmute: rc 0x%X", (unsigned)rc);
    }
    static const char* names[] = {"now", "min", "max"};
    for (int i = 0; i < 3; i++) {
        d[0] = d[1] = 0;
        rc = usb.control(h, 0xA1, 0x81 + i, 0x0200, unit, d, 2, 500);
        g_log.line("  input volume %s: rc 0x%X  %.1f dB", names[i], (unsigned)rc, (int16_t)(d[0] | d[1] << 8) / 256.0);
    }
}

int32_t Capture::setupB(void* h) {
    int32_t rc = usb.setAlt(h, AUDIO_IF, AUDIO_ALT);
    g_log.line("Route B set alternate %d: 0x%08X", AUDIO_ALT, (unsigned)rc);
    if (rc < 0) return rc;
    uint8_t f[3] = {0x80, 0xBB, 0x00};  // 48000, little-endian
    int32_t r2 = usb.control(h, 0x22, 0x01, 0x0100, AUDIO_EP, f, 3, 500);
    memset(f, 0, 3);
    int32_t r3 = usb.control(h, 0xA2, 0x81, 0x0100, AUDIO_EP, f, 3, 500);
    g_log.line("  set 48000 Hz: 0x%08X, read back 0x%08X = %d Hz", (unsigned)r2, (unsigned)r3, f[0] | f[1] << 8 | f[2] << 16);
    logCableControls(h);
    return 0;
}

void Capture::runB() {
    std::lock_guard<std::mutex> hold(usbLock);
    bool lastOpen = true;
    while (want == RUN_B) {
        const InputDevice in = kInputs[input];
        packetLen = in.packetLen;
        void* h = usb.openVidPid(in.vid, in.pid);
        if (h || lastOpen) g_log.line("Route B open %s: %s", in.name, h ? "ok" : "FAILED (null), retrying");
        lastOpen = h != nullptr;
        cable = h ? 1 : 0;
        if (!h) { setStatus(std::string(in.name) + " not found. Is it plugged in?"); enumerate(false); usleep(500000); continue; }
        int32_t active = usb.driverActive(h, AUDIO_IF), rc = usb.claim(h, AUDIO_IF);
        bool detached = false, claimed = rc >= 0;
        g_log.line("  PS4 driver active: 0x%08X, claim: 0x%08X", (unsigned)active, (unsigned)rc);
        if (!claimed) {
            int32_t d = usb.detachDriver(h, AUDIO_IF);
            detached = d >= 0;
            rc = usb.claim(h, AUDIO_IF);
            claimed = rc >= 0;
            g_log.line("  detach driver: 0x%08X, claim again: 0x%08X", (unsigned)d, (unsigned)rc);
        }
        const char* step = "claim";
        if (claimed) { step = "setup"; rc = setupB(h); }
        void* x[kXfers] = {};
        if (claimed && rc >= 0) {
            step = "transfer";
            begin(48000, 1);
            stopIso = false;
            inflight = 0;
            pkts = usbMs < 1 ? 1 : usbMs > kPkts ? kPkts : usbMs.load();
            int xfers = pkts >= 4 ? 8 : kXfers;
            lastIsoUs = 0;
            // The layout is found on a full-size transfer that is never submitted.
            if (void* t = usb.allocTransfer(kPkts)) {
                usb.fillIso(t, h, AUDIO_EP, iso[0], kPkts * packetLen, kPkts, isoDone, this, 0);
                usb.setIsoLengths(t, packetLen);
                if (findIsoLayout((uint8_t*)t, isoDone, this, iso[0], kPkts, packetLen, &layout))
                    g_log.line("  transfer layout: status +%d, packets +%d, stride %d; %d x %d ms", layout.status, layout.desc,
                               layout.stride, xfers, pkts);
                else {
                    const uint8_t* b = (const uint8_t*)t;
                    for (int r = 0; r < 128; r += 32) {
                        char hex[70];
                        for (int k = 0; k < 32; k++) snprintf(hex + k * 2, 3, "%02x", b[r + k]);
                        g_log.line("  transfer +%02x %s", r, hex);
                    }
                    g_log.line("  UNKNOWN transfer layout, not submitting");
                    rc = -1;
                }
                usb.freeTransfer(t);
            } else { rc = -1; g_log.line("  allocTransfer returned null"); }
            for (int i = 0; i < xfers && rc >= 0; i++) {
                x[i] = usb.allocTransfer(pkts);
                if (!x[i]) { rc = -1; g_log.line("  allocTransfer returned null"); break; }
                usb.fillIso(x[i], h, AUDIO_EP, iso[i], pkts * packetLen, pkts, isoDone, this, 0);
                usb.setIsoLengths(x[i], packetLen);
            }
            if (onRunB) onRunB();
            for (int i = 0; i < xfers && rc >= 0; i++) {
                inflight++;
                rc = usb.submit(x[i]);
                if (rc < 0) { inflight--; g_log.line("  submit %d: 0x%08X", i, (unsigned)rc); }
            }
            if (rc >= 0) {
                g_log.line("Route B streaming");
                setStatus("Capturing: direct USB, 48000 Hz, mono");
                capturing = true;
                int64_t t0 = nowUs();
                bool warned = false;
                while (want == RUN_B && inflight > 0) {
                    UsbTimeval tv = {0, 100000};
                    int32_t e = usb.handleEvents(&tv);
                    if (e < 0) usleep(5000);
                    if (!warned && nowUs() - t0 > 3000000 && !firstUs) {
                        warned = true;
                        g_log.line("  no audio after 3 s; events 0x%08X, packet errors %u", (unsigned)e, usbPacketErrors.load());
                        setStatus("USB stream opened but no audio is arriving");
                    }
                }
                capturing = false;
                g_log.line("Route B stopped, packet errors %u", usbPacketErrors.load());
            }
            stopIso = true;
            for (void* t : x) if (t) usb.cancel(t);
            for (int64_t t0 = nowUs(); inflight > 0 && nowUs() - t0 < 2000000;) {
                UsbTimeval tv = {0, 50000};
                if (usb.handleEvents(&tv) < 0) usleep(5000);
            }
            if (inflight == 0) { for (void* t : x) if (t) usb.freeTransfer(t); }
            else g_log.line("  %d transfers never finished; left allocated", inflight.load());
        }
        if (claimed) { usb.setAlt(h, AUDIO_IF, 0); usb.release(h, AUDIO_IF); }
        if (detached) g_log.line("  give cable back to PS4 driver: 0x%08X", (unsigned)usb.attachDriver(h, AUDIO_IF));
        usb.close(h);
        if (rc < 0) {
            char b[80];
            snprintf(b, sizeof b, "Route B FAILED at %s: 0x%08X", step, (unsigned)rc);
            g_log.line("%s", b);
            setStatus(b);
            while (want == RUN_B) usleep(100000);  // don't hammer the device; Circle tries again
        } else if (want == RUN_B) usleep(1000000);
    }
}

// ---------- microphone through the PS4 ----------

// The PS4 expects 48000 Hz but does not set it again, and the microphone starts at +7 dB, which clips on loud singing.
void Capture::prepareMic() {
    std::lock_guard<std::mutex> hold(usbLock);
    enumerate(false);
    const InputDevice& in = kInputs[INPUT_MIC];
    void* h = usb.openVidPid(in.vid, in.pid);
    if (!h) return;
    uint8_t f[3] = {0x80, 0xBB, 0x00}, gain[2] = {0, 0};
    int32_t a = usb.control(h, 0x22, 0x01, 0x0100, AUDIO_EP, f, 3, 500);
    int32_t b = usb.control(h, 0x21, 0x01, 0x0200, in.featureUnit << 8, gain, 2, 500);
    g_log.line("microphone set to 48000 Hz: 0x%X, 0 dB: 0x%X", (unsigned)a, (unsigned)b);
    usb.close(h);
}

void Capture::runMic() {
    if (loadAudioIn) loadAudioIn();
    if (!ainOk) { setStatus("The PS4 microphone library did not load"); usleep(500000); return; }
    static const uint32_t kTypes[] = {1, 0};        // both were clean
    // 16 to 48 kHz: a 48-tap windowed sinc, 16 taps for each of the three new samples.
    float fir[48], past[16 + 256] = {};
    double sum = 0;
    for (int i = 0; i < 48; i++) {
        double t = i - 23.5, w = 0.5 + 0.5 * cos(M_PI * t / 24);
        fir[i] = (float)(sin(M_PI * t * 0.93 / 3) / (M_PI * t / 3) * w);
        sum += fir[i];
    }
    for (float& v : fir) v *= (float)(3 / sum);
    bool ready = false;
    int failed = 0;
    while (want == RUN_MIC) {
        if (!ready) { prepareMic(); ready = cable != 0; }
        if (cable == 0) { setStatus("Microphone not found. Is it plugged in?"); ready = false; failed = 0; usleep(300000); continue; }
        Config c;
        c.type = kTypes[micTry % 2];
        c.freq = 16000;
        c.fmt = FMT_S16_MONO;
        int32_t h = openPort(c);
        if (failed < 2) g_log.line("microphone %s = 0x%08X", describe(c).c_str(), (unsigned)h);
        if (h < 0) {
            micTry++;
            if (++failed >= 2) { setStatus("The PS4 will not open the microphone. Unplug it and plug it in again."); usleep(1000000); }
            continue;
        }
        begin(48000, 1);
        blockFrames = c.len * 3;
        setStatus("Microphone through the PS4");
        if (onRunB) onRunB();
        int64_t t0 = nowUs(), heardAt = t0, zeros = 0, total = 0;
        int bad = 0, top = 0;
        bool silent = false;
        capturing = true;
        while (want == RUN_MIC && cable != 0 && bad < 50 && !silent) {
            int64_t t = nowUs();
            int32_t rc = ain.input(h, block);
            if (rc < 0) { bad++; readErrors++; usleep(2000); continue; }
            bad = 0;
            const int16_t* s = (const int16_t*)block;
            int16_t out[256 * 3];
            for (uint32_t i = 0; i < c.len; i++) {
                past[16 + i] = s[i];
                if (s[i]) heardAt = t; else zeros++;
                if (abs((int)s[i]) > top) top = abs((int)s[i]);
            }
            total += c.len;
            silent = t - heardAt > 5000000;         // a real microphone always hisses a little
            for (uint32_t i = 0; i < c.len; i++) for (int k = 0; k < 3; k++) {
                float v = 0;
                for (int j = 0; j < 16; j++) v += past[16 + i - j] * fir[j * 3 + k];
                out[i * 3 + k] = (int16_t)lrintf(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
            }
            memmove(past, past + c.len, 16 * sizeof(float));
            process(out, c.len * 3);
            if (nowUs() - t < 100) usleep(500);
        }
        capturing = false;
        blockFrames = 0;
        g_log.line("microphone stopped after %.1f s: %d Hz, peak %d, %d%% exact zeros%s, close 0x%X", (nowUs() - t0) / 1e6, measuredRate(), top,
                   total ? (int)(zeros * 100 / total) : 0, silent ? ", SILENT, trying the other port" : bad ? ", READ ERRORS" : "", (unsigned)ain.close(h));
        ready = false;
        if (silent || bad) { micTry++; setStatus("Looking for the microphone's sound"); usleep(200000); }
    }
}

// ---------- threads ----------

void Capture::worker() {
    for (;;) {
        Route r = want;
        if (r == SCAN_A) {
            if (!ainOk) { setStatus("AudioIn library not available. Press CIRCLE for route B."); want.compare_exchange_strong(r, IDLE); }
            else if (scanA()) want.compare_exchange_strong(r, RUN_A);
            else if (want.compare_exchange_strong(r, IDLE)) setStatus("Route A: no port would open. Press CIRCLE for route B.");
        } else if (r == RUN_A) runA();
        else if (r == RUN_B) {
            if (usbOk) runB();
            else { setStatus("USB library not available"); want.compare_exchange_strong(r, IDLE); }
        } else if (r == RUN_MIC) runMic();
        else usleep(50000);
    }
}

void Capture::start() {
    if (usbOk) {  // before any thread can use the library
        int32_t rc = usb.init();
        g_log.line("sceUsbdInit = 0x%08X", (unsigned)rc);
        if (rc < 0) usbOk = false;
        else describe();
    }
    if (usbOk) std::thread([this] { watch(); }).detach();
    std::thread([this] { worker(); }).detach();
}

// ---------- identity ----------

void IdentityCheck::update(bool present, bool signal, double now) {
    State old = state;
    switch (state) {
    case WAIT_SIGNAL: if (present && signal) state = UNPLUG; break;
    case UNPLUG: if (!present) state = CHECKING; break;
    case CHECKING:
        if (present) state = UNPLUG;
        else if (now - since > 3) state = signal ? WRONG_SOURCE : REPLUG;
        break;
    case REPLUG: if (present && signal) state = VERIFIED; else if (!present && signal) state = WRONG_SOURCE; break;
    default: break;
    }
    if (state != old) since = now;
}

const char* IdentityCheck::text() const {
    switch (state) {
    case WAIT_SIGNAL: return "waiting for sound from the cable";
    case UNPLUG: return "UNPLUG the cable now, to prove it is the source";
    case CHECKING: return "cable unplugged, checking for silence...";
    case REPLUG: return "silent, good. PLUG the cable back in";
    case VERIFIED: return "VERIFIED: the sound comes from the cable";
    default: return "WRONG SOURCE: sound continues without the cable";
    }
}
