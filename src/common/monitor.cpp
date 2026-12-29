#include "monitor.h"
#include <math.h>
#include <string.h>
#include <unistd.h>
#include "capture.h"
#ifdef __SSE2__
#include <xmmintrin.h>
#endif

Monitor g_mon;

void Monitor::push(const int16_t* s, int n, int ch) {
    if (ring.write(s, n, ch) < n) overflows++;
}

// Reads the ring at a very slightly variable speed. The cable and the PS4's output have separate
// clocks, so at exactly 1:1 the ring would slowly drain or fill and click every so often.
void Monitor::render(int16_t* o, int n) {
    const int target = safety + inputBlock / 2;     // average spare: input arrives in lumps
    int avail = ring.available();
    if (usedTarget != target) {                     // first block, or the setting changed: start again
        if (flowing) tail = last;
        usedTarget = target;
        flowing = false;
    }
    int need = (int)(pos + n * ratio) + 4;          // 4-point interpolation
    if (flowing && avail < need) {
        underruns++;
        flowing = false;
        tail = last;
    }
    // Begin just after an input block landed: what is stored then must last until the next one.
    const int lump = inputBlock, first = safety + (lump / 2 > lump - n ? lump / 2 : lump - n);
    if (!flowing && avail >= n + 4 + first) {       // enough stored: begin, dropping anything older
        ring.skip(avail - (n + 4 + first));
        avail = n + 4 + first;
        pos = 0; ratio = 1 + learned; avg = target; env = 0;
        flowing = true;
    } else if (flowing && avail - need > target + 1920 + inputBlock) {   // 40 ms too much, after a stall
        skips++;
        ring.skip(avail - need - target);
        avail = need + target;
        avg = target; env = 0; tail = last;
    }
    for (int i = 0; i < n; i++) {
        float v = 0;
        if (flowing) {
            int k = (int)pos;
            float f = (float)(pos - k), a = ring.at(k), b = ring.at(k + 1), c = ring.at(k + 2), d = ring.at(k + 3);
            v = b + 0.5f * f * (c - a + f * (2 * a - 5 * b + 4 * c - d + f * (3 * (b - c) + d - a)));
            pos += ratio;
            if (env < 1) env += 1.0f / 128;         // short fades hide the edges of a gap
            v *= env > 1 ? 1 : env;
        }
        tail *= 0.95f;                              // the old sound fades out under the new
        v += tail;
        last = v;
        dry[i] = v / 32768;
    }
    const float *l = dry, *rt = dry;
    if (effect) { effect(dry, fxL, fxR, n); l = fxL; rt = fxR; }
    const float wanted = muted ? 0 : powf(10, gainDb / 20);
    int peak = 0, clip = 0, rp = recPos;
    const bool r = recState == 1;
    for (int i = 0; i < n; i++) {
        gain += (wanted - gain) * 0.002f;           // about 10 ms, so volume changes don't click
        for (int c = 0; c < 2; c++) {
            float v = (c ? rt : l)[i] * gain * 32768;
            if (v > 32767) { v = 32767; clip++; }
            if (v < -32768) { v = -32768; clip++; }
            int16_t q = (int16_t)lrintf(v);
            o[i * 2 + c] = q;
            int m = q < 0 ? -(int)q : q;
            if (m > peak) peak = m;
            if (r && rp < kRecFrames) rec[rp * 2 + c] = q;
        }
        if (r && rp < kRecFrames) rp++;
    }
    if (r) { recPos = rp; if (rp >= kRecFrames) recState = 2; }
    if (flowing) {
        int k = (int)pos;
        ring.skip(k);
        pos -= k;
        int spare = avail - k - 4;
        if (spare < lowest) lowest = spare;
        avg += (spare - avg) * n / (0.5 * kRate);   // half-second average
        auto limit = [](double v) { return v > 0.002 ? 0.002 : v < -0.002 ? -0.002 : v; };   // 3.5 cents of pitch
        double e = (avg - target) * 5e-6;           // 100 samples off = 500 ppm, under 1 cent
        learned = limit(learned + e * n / (17.0 * kRate));
        ratio = 1 + limit(learned + e);
        driftPpm = (int)lrint((ratio - 1) * 1e6);
        fill = (float)avg;
    }
    if (peak > outPeak) outPeak = peak;
    if (clip) clipped += clip;
}

void Monitor::loop() {
#ifdef __SSE2__
    _mm_setcsr(_mm_getcsr() | 0x8040);              // treat vanishingly small numbers as 0; they are very slow
#endif
    if (onThread) onThread();
    static int16_t buf[2][kMaxBlock * 2];           // two: the port may still be reading the last one
    const int64_t period = (int64_t)block * 1000000 / kRate;
    int64_t prev = 0, begun = Capture::nowUs();
    // The empty port takes its first blocks at once. Give it silence, not the ring's spare samples.
    for (int i = 0; i < 3 && run; i++) out.output(port, buf[0]);
    for (int i = 0; run; i ^= 1) {
        int32_t rc = 0;
        if (mode != SAFE) rc = out.output(port, nullptr);
        int64_t freed = Capture::nowUs();           // the port has started its last block
        if (rc >= 0 && holdUs()) usleep(holdUs());
        int64_t t = Capture::nowUs();
        if (rc >= 0) {
            render(buf[i], block);
            int us = (int)(Capture::nowUs() - t);
            if (us > workUs) workUs = us;
            rc = out.output(port, buf[i]);
        }
        int64_t now = Capture::nowUs();
        if (rc < 0) { outErrors++; lastError = rc; usleep(5000); prev = 0; continue; }
        bool late = mode == SAFE ? now - prev > period * 2 : now - freed > period;
        if (prev && late && now - begun > 500000) lateBlocks++;
        prev = now;
        if (!outT0) outT0 = now; else outFrames += block;
        outT1 = now;
    }
}

int32_t Monitor::start() {
    stop();
    port = out.open(block);
    if (port < 0) return port;
    outFrames = 0; outT0 = 0; outT1 = 0;
    usedTarget = -1; flowing = false;
    run = true;
    thread = std::thread([this] { loop(); });
    return port;
}

void Monitor::stop() {
    if (!run) return;
    run = false;
    thread.join();
    out.output(port, nullptr);
    out.close(port);
    port = -1;
}

void Monitor::resetCounters() {
    underruns = lateBlocks = skips = overflows = outErrors = 0;
    lastError = 0; workUs = 0; clipped = 0; lowest = 1 << 30;
}

// USB frame (1 ms) + input block (half of it is already in the average fill) + spare samples
// + the block being filled + the block already playing. SAFE has one more block waiting; FASTEST saves the time held back.
float Monitor::latencyMs() const {
    return 1 + (inputBlock / 2 + fill + block * (mode == SAFE ? 3 : 2)) * 1000.0f / kRate - holdUs() / 1000.0f + effectMs;
}

int Monitor::outRate() const {
    int64_t t0 = outT0, dt = outT1 - t0;
    return t0 && dt > 500000 ? (int)(outFrames * 1000000 / dt) : 0;
}
