// Usage: test_amp <guitar.wav or -> <scratch folder>. Tests the amp engine and cab loader on the PC.
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>
#include <chrono>
#include <complex>
#include <new>
#include <vector>
#include "../src/dsp/amp.h"
#include "../src/dsp/ir_loader.h"
static bool forbid;
__attribute__((noinline)) void* operator new(size_t n) { assert(!forbid); void* p = malloc(n); if (!p) abort(); return p; }
__attribute__((noinline)) void operator delete(void* p) noexcept { assert(!forbid); free(p); }
__attribute__((noinline)) void operator delete(void* p, size_t) noexcept { assert(!forbid); free(p); }

typedef std::vector<float> V;
static void run(Amp& a, const V& in, V& l, V& r, int block = 256) {
    l.resize(in.size()); r.resize(in.size());
    forbid = true;
    for (size_t i = 0; i < in.size(); i += block) a.process(&in[i], &l[i], &r[i], (int)std::min<size_t>(block, in.size() - i));
    forbid = false;
}
static float peak(const V& v, size_t from = 0, size_t to = 1u << 30) { float p = 0; for (size_t i = from; i < v.size() && i < to; i++) p = std::max(p, fabsf(v[i])); return p; }
static double rms(const V& v, size_t from, size_t to) { double s = 0; for (size_t i = from; i < to; i++) s += v[i] * v[i]; return sqrt(s / (to - from)); }
static double db(double x) { return 20 * log10(x + 1e-15); }
static V sine(double f, double amp, int n) { V v(n); for (int i = 0; i < n; i++) v[i] = amp * sin(2 * M_PI * f * i / 48000); return v; }
static double mag(const float* h, int n, double f) { std::complex<double> s; for (int i = 0; i < n; i++) s += (double)h[i] * std::polar(1.0, -2 * M_PI * f * i / 48000); return std::abs(s); }
static Amp* fresh(int p) { static Amp* a; delete a; a = new Amp; a->load(kPresets[p]); V z(48000), l, r; run(*a, z, l, r); return a; }
static void cabOff(Amp& a) { CabIr off; assert(a.setCab(off)); assert(!a.setCab(off)); V z(4800), l, r; run(a, z, l, r); }

static void put(FILE* f, uint32_t v, int n) { for (int i = 0; i < n; i++) fputc(v >> 8 * i, f); }
static void wav(const char* path, const V& x, int rate, int fmt, int bits, int ch) {
    FILE* f = fopen(path, "wb"); uint32_t bytes = x.size() * ch * bits / 8;
    fputs("RIFF", f); put(f, 48 + bytes, 4); fputs("WAVELIST", f); put(f, 3, 4); fputs("abc", f); fputc(0, f);   // odd-sized chunk first
    fputs("fmt ", f); put(f, 16, 4); put(f, fmt, 2); put(f, ch, 2); put(f, rate, 4); put(f, rate * ch * bits / 8, 4); put(f, ch * bits / 8, 2); put(f, bits, 2);
    fputs("data", f); put(f, bytes, 4);
    for (float v : x) for (int c = 0; c < ch; c++) { float s = c ? -0.9f : v; uint32_t u; if (fmt == 3) memcpy(&u, &s, 4); else u = (uint32_t)(int32_t)llrint(s * (double)((1ll << (bits - 1)) - 1)); put(f, u, bits / 8); }
    fclose(f);
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    assert(argc == 3);
    V l, r;
    for (int p = 0; p < VOICE_COUNT; p++) {     // silence stays silent
        Amp& a = *fresh(p); V z(48000); run(a, z, l, r); assert(peak(l) < 1e-6f && peak(r) < 1e-6f);
    }
    {   // delay: bypass and amp path line up, and match the stated latency
        Amp& a = *fresh(0); cabOff(a); a.set(P_REVERB, 0); a.set(P_GATE, -80);
        V z(24000), in(4800); run(a, z, l, r); in[100] = 0.01f; run(a, in, l, r);
        int at = std::max_element(l.begin(), l.end(), [](float x, float y) { return fabsf(x) < fabsf(y); }) - l.begin();
        a.bypass = true; run(a, z, l, r); run(a, in, l, r);
        int by = std::max_element(l.begin(), l.end()) - l.begin();
        printf("delay: amp %d, bypass %d samples\n", at - 100, by - 100);
        assert(abs(at - 100 - 16) <= 2 && by - 100 == 16 && fabsf(l[by] - 0.01f) < 1e-4f);
    }
    {   // EQ and gain
        Amp& a = *fresh(0); cabOff(a); a.set(P_GATE, -80); a.set(P_REVERB, 0); a.set(P_DRIVE, 0); a.set(P_LEVEL, -12);
        struct { int p; double f; } t[] = {{P_BASS, 45}, {P_MID, 650}, {P_TREBLE, 9000}, {P_GAIN, 1000}, {P_LEVEL, 1000}};
        for (auto& e : t) {
            float base = e.p == P_LEVEL ? -12 : 0, step = 9; double g[2];
            for (int k = 0; k < 2; k++) { a.set(e.p, base + k * step); run(a, sine(e.f, 0.004, 48000), l, r); g[k] = rms(l, 24000, 48000); }
            a.set(e.p, base);
            printf("%s +9: %.1f dB at %.0f Hz\n", kParams[e.p].name, db(g[1] / g[0]), e.f);
            assert(fabs(db(g[1] / g[0]) - 9) < 1.0);
        }
    }
    for (int p = 1; p < VOICE_COUNT; p++) for (double f : {1245.0, 3951.0}) {    // aliasing: energy that is not on a harmonic
        Amp& a = *fresh(p); cabOff(a); a.set(P_REVERB, 0); a.set(P_DRIVE, 10); a.set(P_GATE, -80);
        run(a, sine(f, 0.3, 96000), l, r);
        const int N = 48000; std::vector<double> w(N); double tot = 0, alias = 0;    // whole Hz bins, f is an integer
        for (int i = 0; i < N; i++) w[i] = l[48000 + i];
        for (int k = 50; k < 12000; k += 1) if (k % (int)f == 0 || k % 7 == 0) {     // every 7th bin samples the floor
            double c = 2 * cos(2 * M_PI * k / N), s0 = 0, s1 = 0, s2 = 0; for (double x : w) { s0 = x + c * s1 - s2; s2 = s1; s1 = s0; }
            double e = s1 * s1 + s2 * s2 - c * s1 * s2; if (k % (int)f == 0) tot += e; else alias = std::max(alias, e);
        }
        printf("%s full drive, %.0f Hz: worst alias %.0f dB\n", kPresets[p].name, f, 10 * log10(alias / tot));
        assert(10 * log10(alias / tot) < -50);
    }
    {   // delay: right time and shrinking repeats; tremolo: right speed and depth
        Amp& a = *fresh(0); cabOff(a); a.set(P_REVERB, 0); a.set(P_GATE, -80); a.set(P_DELAY, 10); a.set(P_DELAYMS, 250); a.set(P_REPEATS, 5);
        V z(480000), in(48000); run(a, z, l, r); for (int i = 0; i < 48; i++) in[i] = 0.01f * sinf(i * (float)M_PI / 24); run(a, in, l, r);
        double e[3]; for (int k = 0; k < 3; k++) e[k] = rms(l, k * 12000 + (k ? 0 : 0), k * 12000 + 400);
        double quiet = rms(l, 6000, 11500); printf("delay: direct %.1f, repeats %.1f %.1f, between %.1f dB\n", db(e[0]), db(e[1]), db(e[2]), db(quiet));
        assert(e[1] > 10 * quiet && e[0] > e[1] && e[1] > 1.5 * e[2] && e[2] > 5 * quiet);
        a.set(P_DELAY, 0); a.set(P_TREM, 10); a.set(P_TREMHZ, 4); run(a, z, l, r); run(a, sine(1000, 0.01, 96000), l, r);
        int dips = 0; bool low = false; float top = peak(l, 48000); for (int i = 48000; i < 96000; i += 480) { bool now = peak(l, i, i + 480) < top * 0.3f; dips += now && !low; low = now; }
        printf("tremolo: %d dips in a second\n", dips); assert(abs(dips - 4) <= 1 && peak(l, 48000) < 0.89f);
    }
    {   // vocal compressor: evens out loud and quiet, and is a straight wire at 0
        Amp& a = *fresh(VOICE_VOCAL); a.set(P_REVERB, 0); a.set(P_GATE, -80); double g[2][2];
        for (int c = 0; c < 2; c++) { a.set(P_DRIVE, c * 6); for (int k = 0; k < 2; k++) { V z(24000); run(a, z, l, r); run(a, sine(400, k ? 0.3 : 0.03, 96000), l, r); g[c][k] = db(rms(l, 48000, 96000)); } }
        printf("vocal: 20 dB of singing becomes %.1f dB, or %.1f dB with the compressor\n", g[0][1] - g[0][0], g[1][1] - g[1][0]);
        assert(fabs(g[0][1] - g[0][0] - 20) < 0.5 && g[1][1] - g[1][0] < 12 && g[1][1] - g[1][0] > 3);
    }
    {   // gate: shuts on hum and hiss, opens on a note
        Amp& a = *fresh(2); V in(96000); for (float& v : in) v = (rand() / (float)RAND_MAX - 0.5f) * 0.0016f;
        run(a, in, l, r); assert(peak(l, 48000) < 1e-4f); assert(a.gateGain == 0);
        run(a, sine(110, 0.05, 4800), l, r); assert(a.gateGain > 0.99f && peak(l) > 0.02f);
    }
    {   // limiter, wild knobs, bad samples
        Amp& a = *fresh(2); srand(1);
        for (int k = 0; k < 400; k++) {
            for (int i = 0; i < P_COUNT; i++) a.set(i, kParams[i].min + rand() / (float)RAND_MAX * (kParams[i].max - kParams[i].min));
            if (k % 10 == 0) a.setVoice((AmpVoice)(rand() % VOICE_COUNT));
            V in(1024); for (float& v : in) v = (rand() / (float)RAND_MAX - 0.5f) * (k % 7 == 0 ? 8 : 1);
            if (k % 50 == 0) { in[5] = NAN; in[6] = INFINITY; in[7] = 1e30f; }
            run(a, in, l, r);
            for (int i = 0; i < 1024; i++) assert(fabsf(l[i]) <= 0.8915f && fabsf(r[i]) <= 0.8915f);
        }
        a.load(kPresets[2]); V z(960000); run(a, z, l, r); assert(peak(l, 950000) < 1e-5f);    // and it settles again
    }
    {   // turning knobs, changing voice or cab, and bypassing must not click: look for energy far above a 110 Hz tone
        int clicks = 0;
        for (int what = 0; what < P_COUNT + 3; what++) {
            Amp& a = *fresh(0); a.set(P_DRIVE, 0); a.set(P_GATE, -80); if (what < P_COUNT + 1) cabOff(a);
            if (what == P_DELAYMS || what == P_REPEATS) a.set(P_DELAY, 5);
            if (what == P_TREMHZ) a.set(P_TREM, 5);
            V z(24000); run(a, z, l, r);
            V in = sine(110, 0.05, 48000), all; float still = 0, moved = 0;
            for (int b = 0; b < 48000 / 256; b++) {
                if (b == 90) {
                    if (what == P_DELAYMS) a.set(P_DELAYMS, 500); else if (what == P_GATE) a.set(P_GATE, -70); else if (what < P_COUNT) a.set(what, what == P_LEVEL ? -20 : kParams[what].max);
                    else if (what == P_COUNT) a.setVoice(VOICE_CRUNCH);
                    else if (what == P_COUNT + 1) { static CabIr c; makeCab(CAB_4X12, &c); assert(a.setCab(c)); }
                    else a.bypass = true;
                }
                V x(in.begin() + b * 256, in.begin() + b * 256 + 256); run(a, x, l, r); all.insert(all.end(), l.begin(), l.end());
            }
            for (size_t i = 12000; i < all.size(); i++) { float d = fabsf(all[i] - all[i - 1]); if (i < 23000) still = std::max(still, d); else moved = std::max(moved, d); }
            float after = 0; for (size_t i = all.size() - 6000; i < all.size(); i++) after = std::max(after, fabsf(all[i] - all[i - 1]));
            bool fine = moved <= std::max(still, after) * 1.6f + 0.002f;
            if (!fine) printf("CLICK control %d: before %.5f, moving %.5f, after %.5f\n", what, still, moved, after);
            clicks += !fine;
        }
        assert(!clicks); puts("no clicks from any control");
    }
    {   // block size does not matter; convolution matches the plain definition
        V in(8192); srand(3); for (float& v : in) v = (rand() / (float)RAND_MAX - 0.5f) * 0.2f; V a1, b1;
        run(*fresh(1), in, a1, r, 256); run(*fresh(1), in, b1, r, 1024); assert(a1 == b1);
        Amp& a = *fresh(0); a.bypass = false; cabOff(a); a.set(P_REVERB, 0); V z(24000); run(a, z, l, r);
        V dry, wet; run(a, in, dry, r); run(a, z, l, r);
        static CabIr c; makeCab(CAB_4X12, &c); assert(a.setCab(c)); run(a, z, l, r); run(a, in, wet, r);
        double worst = 0; for (int i = 0; i < 8192; i += 37) { double s = 0; for (int k = 0; k < c.len && k <= i; k++) s += c.h[k] * dry[i - k]; worst = std::max(worst, fabs(s - wet[i])); }
        printf("cab error against direct sum %.1e\n", worst); assert(worst < 1e-3);
    }
    {   // built-in cabs and the loader
        static CabIr c[3], got; std::string dir = argv[2], e;
        for (int k : {CAB_1X12, CAB_4X12}) { makeCab(k, &c[k]); printf("cab %d:", k); for (double f : {60, 100, 200, 500, 1000, 2500, 4000, 6000, 8000, 12000}) printf(" %.0f:%.0f", f, db(mag(c[k].h, c[k].len, f))); puts(""); 
            assert(db(mag(c[k].h, c[k].len, 2500) / mag(c[k].h, c[k].len, 10000)) > 25); }
        V x(c[1].h, c[1].h + c[1].len); float top = peak(x); for (float& v : x) v *= 0.8f / top;
        struct { int rate, fmt, bits, ch; } t[] = {{48000, 1, 16, 1}, {48000, 1, 24, 2}, {48000, 1, 32, 1}, {48000, 3, 32, 2}, {96000, 1, 24, 1}, {44100, 1, 16, 1}};
        for (auto& w : t) {
            // For other rates, sample the same response at that rate using band-limited interpolation.
            V y; if (w.rate == 48000) { y.assign(300, 0.0f); y.insert(y.end(), x.begin(), x.end()); }
            else for (int i = 0; i < (int)(x.size() * (double)w.rate / 48000); i++) { double p = i * 48000.0 / w.rate, s = 0; for (int k = std::max(0, (int)p - 40); k < (int)x.size() && k < p + 40; k++) { double d = (p - k) * M_PI; s += x[k] * (fabs(d) < 1e-9 ? 1 : sin(d) / d) * (0.5 + 0.5 * cos((p - k) / 41 * M_PI)); } y.push_back(s); }
            std::string p = dir + "/ir.wav"; wav(p.c_str(), y, w.rate, w.fmt, w.bits, w.ch);
            assert(loadCab(p.c_str(), &got, &e));
            double bad = 0; for (double f = 100; f < 6000; f *= 1.1) bad = std::max(bad, fabs(db(mag(got.h, got.len, f) / mag(c[1].h, c[1].len, f))));
            printf("IR %d Hz %d-bit fmt %d %d ch: within %.2f dB\n", w.rate, w.bits, w.fmt, w.ch, bad); assert(bad < 0.7);
        }
        std::string p = dir + "/bad.wav"; FILE* f = fopen((dir + "/ir.wav").c_str(), "rb"); static uint8_t raw[20000]; int n = fread(raw, 1, sizeof raw, f); fclose(f);
        for (int k = 0; k < 3000; k++) {          // damaged files: any answer is fine, a crash is not
            uint8_t b[20000]; memcpy(b, raw, n); int m = rand() % n; for (int j = 0; j < 4; j++) b[rand() % 70] = rand();
            f = fopen(p.c_str(), "wb"); fwrite(b, 1, k % 2 ? m % 400 : 3000, f); fclose(f);
            if (loadCab(p.c_str(), &got, &e)) for (int i = 0; i < got.len; i++) assert(std::isfinite(got.h[i]));
        }
        assert(!loadCab("/nonexistent", &got, &e));
    }
    if (strcmp(argv[1], "-")) {    // real guitar: similar loudness, no limiter squashing at preset settings
        FILE* f = fopen(argv[1], "rb"); assert(f); fseek(f, 44, SEEK_SET); std::vector<int16_t> s(480000); s.resize(fread(s.data(), 2, 480000, f)); fclose(f);
        V in; for (int16_t v : s) in.push_back(v / 32768.0f); double lo = 99, hi = -99;
        for (int p = 0; p < 3; p++) { run(*fresh(p), in, l, r); double d = db(rms(l, 0, l.size())); printf("%s %.1f dBFS, peak %.1f\n", kPresets[p].name, d, db(peak(l))); lo = std::min(lo, d); hi = std::max(hi, d); }
        assert(hi - lo < 3);
    }
#ifdef __OPTIMIZE__
    {   // speed, worst voice and longest cab
        Amp& a = *fresh(2); static CabIr c; makeCab(CAB_4X12, &c); c.len = CabIr::kMax; a.setCab(c); V in = sine(110, 0.3, 480000);
        auto t = std::chrono::steady_clock::now(); run(a, in, l, r);
        double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count();
        printf("speed here: %.0f us per 256-sample block\n", s / 1875 * 1e6);
    }
#endif
    puts("PASSED");
}
