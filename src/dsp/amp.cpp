#include "amp.h"
#include <math.h>
#include <string.h>
#ifdef __SSE2__
#include <emmintrin.h>
#endif

static const double kPi = 3.14159265358979323846;
// n is a multiple of 4.
static inline float dot(const float* a, const float* b, int n) {
#ifdef __SSE2__
    __m128 s = _mm_setzero_ps();
    for (int i = 0; i < n; i += 4) s = _mm_add_ps(s, _mm_mul_ps(_mm_loadu_ps(a + i), _mm_loadu_ps(b + i)));
    s = _mm_add_ps(s, _mm_movehl_ps(s, s));
    return _mm_cvtss_f32(_mm_add_ss(s, _mm_shuffle_ps(s, s, 1)));
#else
    float s = 0;
    for (int i = 0; i < n; i++) s += a[i] * b[i];
    return s;
#endif
}
static float lin(float db) { return powf(10, db / 20); }

const ParamInfo kParams[P_COUNT] = {
    {"Noise gate", "dB", -80, -30, 2}, {"Input gain", "dB", -12, 24, 1}, {"Drive", "", 0, 10, 0.5f}, {"Bass", "dB", -12, 12, 1},
    {"Mid", "dB", -12, 12, 1},         {"Treble", "dB", -12, 12, 1},    {"Reverb", "", 0, 10, 0.5f}, {"Level", "dB", -30, 12, 1},
    {"Delay", "", 0, 10, 0.5f},         {"Delay time", "ms", 40, 1200, 10}, {"Delay repeats", "", 0, 10, 0.5f},
    {"Tremolo", "", 0, 10, 0.5f},       {"Tremolo speed", "Hz", 1, 12, 0.5f}};

//                                                              gate gain drive bass mid treble reverb level | delay ms repeats trem Hz
const Preset kPresets[VOICE_COUNT] = {
    {"Clean",     VOICE_CLEAN,  CAB_1X12, {-70, 0, 3, 1, -1, 2, 3, 0, 0, 380, 3, 0, 5}},
    {"Crunch",    VOICE_CRUNCH, CAB_1X12, {-64, 0, 5, 0, 2, 1, 2, 0, 0, 380, 3, 0, 5}},
    {"High gain", VOICE_HIGH,   CAB_4X12, {-56, 0, 6, 2, -1, 1, 1, 0, 0, 420, 3, 0, 5}},
    {"Vocal",     VOICE_VOCAL,  CAB_OFF,  {-60, 0, 4, -2, 0, 2, 3, 0, 0, 300, 2, 0, 5}}};

// ---------- filters ----------

void Biquad::set(double B0, double B1, double B2, double A0, double A1, double A2) {
    b0 = B0 / A0; b1 = B1 / A0; b2 = B2 / A0; a1 = A1 / A0; a2 = A2 / A0;
}
void Biquad::lowpass(double fs, double f, double q) {
    double w = 2 * kPi * f / fs, c = cos(w), a = sin(w) / (2 * q);
    set((1 - c) / 2, 1 - c, (1 - c) / 2, 1 + a, -2 * c, 1 - a);
}
void Biquad::highpass(double fs, double f, double q) {
    double w = 2 * kPi * f / fs, c = cos(w), a = sin(w) / (2 * q);
    set((1 + c) / 2, -1 - c, (1 + c) / 2, 1 + a, -2 * c, 1 - a);
}
void Biquad::peak(double fs, double f, double q, double db) {
    double w = 2 * kPi * f / fs, c = cos(w), a = sin(w) / (2 * q), A = pow(10, db / 40);
    set(1 + a * A, -2 * c, 1 - a * A, 1 + a / A, -2 * c, 1 - a / A);
}
void Biquad::lowShelf(double fs, double f, double db) {
    double w = 2 * kPi * f / fs, c = cos(w), A = pow(10, db / 40), s = 2 * sqrt(A) * sin(w) / 2 * sqrt(2.0);
    set(A * (A + 1 - (A - 1) * c + s), 2 * A * (A - 1 - (A + 1) * c), A * (A + 1 - (A - 1) * c - s),
        A + 1 + (A - 1) * c + s, -2 * (A - 1 + (A + 1) * c), A + 1 + (A - 1) * c - s);
}
void Biquad::highShelf(double fs, double f, double db) {
    double w = 2 * kPi * f / fs, c = cos(w), A = pow(10, db / 40), s = 2 * sqrt(A) * sin(w) / 2 * sqrt(2.0);
    set(A * (A + 1 + (A - 1) * c + s), -2 * A * (A - 1 + (A + 1) * c), A * (A + 1 + (A - 1) * c - s),
        A + 1 - (A - 1) * c + s, 2 * (A - 1 - (A + 1) * c), A + 1 - (A - 1) * c - s);
}

// ---------- cabs ----------

void finishCab(CabIr* ir) {
    int fade = ir->len / 4;
    for (int i = 0; i < fade; i++) ir->h[ir->len - 1 - i] *= 0.5f - 0.5f * cosf((float)kPi * i / fade);
    // Even loudness: unity power over 100 Hz to 5 kHz, spaced like musical pitch.
    double sum = 0;
    int count = 0;
    for (double f = 100; f < 5000; f *= 1.0595, count++) {
        double re = 0, im = 0, w = 2 * kPi * f / Amp::kFs;
        for (int i = 0; i < ir->len; i++) { re += ir->h[i] * cos(w * i); im -= ir->h[i] * sin(w * i); }
        sum += re * re + im * im;
    }
    float g = sum > 1e-12 ? (float)(1 / sqrt(sum / count)) : 0;
    for (int i = 0; i < ir->len; i++) ir->h[i] *= g;
}

void makeCab(int which, CabIr* out) {
    *out = CabIr();
    if (which != CAB_1X12 && which != CAB_4X12) return;
    const bool big = which == CAB_4X12;
    const double fs = Amp::kFs;
    Biquad f[8];
    int n = 0;
    f[n++].highpass(fs, big ? 75 : 95, big ? 1.1 : 0.8);        // speaker resonance and rolloff
    f[n++].peak(fs, big ? 115 : 160, 1.0, big ? 4 : 2.5);
    f[n++].peak(fs, big ? 420 : 550, 0.9, big ? -4 : -2.5);     // box dip
    f[n++].peak(fs, big ? 2400 : 2900, 1.3, big ? 4 : 5);       // cone presence
    f[n++].peak(fs, big ? 3900 : 4300, 3.0, big ? 3 : 4);
    f[n++].lowpass(fs, big ? 4800 : 5600, 0.9);                 // a guitar speaker gives up around 5 kHz
    f[n++].lowpass(fs, big ? 5600 : 6800, 0.7);
    f[n++].highShelf(fs, 7000, -10);
    out->len = 1536;
    // Weak early echoes from the box and the other cones give the uneven response of a real cab.
    static const struct { int at; float g; } small[] = {{0, 1}, {13, -0.22f}, {37, 0.16f}, {71, -0.10f}, {163, 0.05f}},
                                             large[] = {{0, 1}, {19, 0.26f}, {31, -0.22f}, {58, 0.13f}, {97, -0.12f}, {211, 0.06f}};
    for (int i = 0; i < out->len; i++) {
        float x = 0;
        if (big) { for (auto& e : large) if (e.at == i) x += e.g; }
        else     { for (auto& e : small) if (e.at == i) x += e.g; }
        for (int k = 0; k < n; k++) x = f[k].run(x);
        out->h[i] = x;
    }
    finishCab(out);
}

// ---------- amp ----------

// Each voice is up to three soft-clipping stages with filters between them.
struct Voice { float tightHz, biteHz, biteDb, driveMin, driveMax; int stages; float gain2, gain3, bias, lpHz, makeup; };
static const Voice kVoices[VOICE_COUNT] = {
    {60, 2500, 2, -6, 16, 1, 1, 1, 0.10f, 9000, 1.0f},
    {110, 900, 4, 12, 36, 2, 2.0f, 1, 0.22f, 7000, 0.21f},
    {150, 1100, 6, 24, 50, 3, 3.5f, 2.2f, 0.18f, 6500, 0.135f},
    {85, 3200, 2, 0, 0, 0, 1, 1, 0, 9000, 1.0f}};

static double bessel(double x) { double s = 1, t = 1; for (int k = 1; k < 30; k++) { t *= x / (2 * k); s += t * t; } return s; }

Amp::Amp() {
    const int n = kOs * kTaps;
    double sum = 0;
    for (int i = 0; i < n; i++) {           // Kaiser-windowed low-pass at 24 kHz, 80 dB
        double t = i - (n - 1) / 2.0, r = 2 * t / (n - 1), x = kPi * t / kOs;
        fir[i] = (float)(sin(x) / x * bessel(7.86 * sqrt(1 - r * r)));
        sum += fir[i];
    }
    for (float& v : fir) v /= (float)sum;
    for (int k = 0; k < kOs; k++) for (int t = 0; t < kTaps; t++) phase[k][t] = fir[t * kOs + k] * kOs;
    gateHp.highpass(kFs, 90, 0.7);          // hum must not hold the gate open
    revHp.highpass(kFs, 220, 0.7);
    dcOut.highpass(kFs, 25, 0.7);
    load(kPresets[0]);
    for (int i = 0; i < P_COUNT; i++) now[i] = target[i];
    echoTime = now[P_DELAYMS] * kFs / 1000;
    makeCab(kPresets[0].cab, &slots[0]);
    retune(true);
}

void Amp::load(const Preset& p) {
    voice = p.voice;
    for (int i = 0; i < P_COUNT; i++) target[i] = p.value[i];
}

bool Amp::setCab(const CabIr& ir) {
    int cur = wantSlot;
    if (usedSlot != cur) return false;
    slots[1 - cur] = ir;
    wantSlot.store(1 - cur, std::memory_order_release);
    return true;
}

// Moves the working values toward the knobs a little at a time, so nothing clicks.
void Amp::retune(bool all) {
    bool ch[P_COUNT];
    for (int i = 0; i < P_COUNT; i++) {
        float t = target[i], d = t - now[i];
        ch[i] = all || d != 0;
        if (all || fabsf(d) < 0.01f) now[i] = t; else now[i] += d * (i == P_BASS || i == P_MID || i == P_TREBLE ? 0.012f : 0.04f);
    }
    // A voice change happens at the bottom of a short fade.
    int v = voice;
    bool swapped = false;
    if (v != nowVoice && (all || nowVoice < 0 || voiceFade < 0.001f)) {
        nowVoice = v;
        const Voice& s = kVoices[v];
        const double fs = (double)kFs * kOs;
        tight.highpass(kFs, s.tightHz, 0.6);
        bite.peak(kFs, s.biteHz, 0.6, s.biteDb);
        for (int i = 0; i < 3; i++) { inter[i].lowpass(fs, s.lpHz, 0.6); inter[i].z1 = inter[i].z2 = 0; dcX[i] = dcY[i] = 0; }
        ch[P_DRIVE] = swapped = true;
    }
    const Voice& s = kVoices[nowVoice];
    if (ch[P_GAIN]) gainLin = lin(now[P_GAIN]);
    if (ch[P_DRIVE]) {
        driveLin = lin(s.driveMin + (s.driveMax - s.driveMin) * now[P_DRIVE] / 10);
        // The clean voice is nearly linear, so more drive must not simply mean louder.
        makeup = s.makeup * (s.stages == 1 ? 4.2f / powf(driveLin, 0.75f) : 1);
    }
    if (swapped) { inG = gainLin * driveLin; outG = makeup; }
    if (ch[P_BASS]) bass.lowShelf(kFs, 130, now[P_BASS]);
    if (ch[P_MID]) mid.peak(kFs, 650, 0.7, now[P_MID]);
    if (ch[P_TREBLE]) treble.highShelf(kFs, 2800, now[P_TREBLE]);
    if (ch[P_REVERB]) { float r = now[P_REVERB] / 10; wet = r * r * 0.7f; dry = 1 - 0.25f * r; }
    if (ch[P_LEVEL]) levelLin = lin(now[P_LEVEL]);
}

// Smooth clipper that reaches exactly 1 at 3, with no corner there.
static inline float soft(float x) {
    x = x > 3 ? 3 : x < -3 ? -3 : x;
    float q = x * x;
    return x * (27 + q) / (27 + 9 * q);
}

void Amp::convolve(const CabIr& ir, float* out, int n) const {
    const float* x = hist + CabIr::kMax;
    if (!ir.len) { memcpy(out, x, n * sizeof(float)); return; }
    int i = 0;
#ifdef __SSE2__
    for (; i + 8 <= n; i += 8) {            // eight outputs at a time, kept in registers
        __m128 a = _mm_setzero_ps(), b = a;
        const float* p = x + i;
        for (int k = 0; k < ir.len; k++) {
            __m128 g = _mm_set1_ps(ir.h[k]);
            a = _mm_add_ps(a, _mm_mul_ps(g, _mm_loadu_ps(p - k)));
            b = _mm_add_ps(b, _mm_mul_ps(g, _mm_loadu_ps(p - k + 4)));
        }
        _mm_storeu_ps(out + i, a);
        _mm_storeu_ps(out + i + 4, b);
    }
#endif
    for (; i < n; i++) {
        float s = 0;
        for (int k = 0; k < ir.len; k++) s += ir.h[k] * x[i - k];
        out[i] = s;
    }
}

void Amp::process(const float* in, float* l, float* r, int n) {
    for (int i = 0; i < n; i += kChunk) {
        int m = n - i < kChunk ? n - i : kChunk;
        chunk(in + i, l + i, r + i, m);
    }
}

void Amp::chunk(const float* in, float* L, float* R, int n) {
    retune(false);
    const Voice& s = kVoices[nowVoice];
    const bool changing = voice != nowVoice;
    const float open = lin(now[P_GATE]), shut = open * 0.4f;     // 8 dB apart, so it doesn't chatter
    const bool gateOff = now[P_GATE] <= kParams[P_GATE].min + 0.01f;
    const float b0 = soft(s.bias);
    float buf[kChunk], thru[kChunk];
    const float inTo = gainLin * driveLin, glide = 0.01f;

    for (int i = 0; i < n; i++) {
        float x = in[i];
        if (!(x > -4 && x < 4)) x = 0;                           // also catches NaN
        dryDelay[dryPos] = x;                                    // bypass, lined up with the amp path
        thru[i] = dryDelay[(dryPos - kTaps) & 63];
        dryPos = (dryPos + 1) & 63;

        float a = fabsf(gateHp.run(x));
        env = a > env ? a : env * 0.9985f;                       // falls by half in 10 ms
        if (gateOff || env > open) hold = kFs / 20;
        else if (env > shut && hold > 0) hold = hold < 480 ? 480 : hold;
        else if (hold > 0) hold--;
        gate += hold > 0 ? (1 - gate) * 0.02f : -gate * 0.0006f; // opens in 1 ms, closes over 35 ms
        if (gate < 1e-5f) gate = 0;
        x *= gate;

        voiceFade += changing ? -voiceFade * 0.02f : (1 - voiceFade) * 0.01f;
        inG += (inTo - inG) * glide;
        outG += (makeup - outG) * glide;
        x = bite.run(tight.run(x)) * inG;

        // Up 8x, clip, down 8x.
        upPos = upPos ? upPos - 1 : kTaps - 1;
        upHist[upPos] = upHist[upPos + kTaps] = x;
        const float* h = upHist + upPos;
        for (int k = 0; k < kOs; k++) {
            float u = dot(h, phase[k], kTaps);
            float g = 1;
            for (int st = 0; st < s.stages; st++) {
                u = soft(u * g + (st & 1 ? -s.bias : s.bias)) + (st & 1 ? b0 : -b0);
                float y = u - dcX[st] + 0.9995f * dcY[st];       // removes the DC the uneven clipping makes
                dcX[st] = u; dcY[st] = y;
                u = inter[st].run(y);
                g = st ? s.gain3 : s.gain2;
            }
            downPos = downPos ? downPos - 1 : kOs * kTaps - 1;
            downHist[downPos] = downHist[downPos + kOs * kTaps] = u;
        }
        float y = dot(downHist + downPos, fir, kOs * kTaps);
        buf[i] = treble.run(mid.run(bass.run(dcOut.run(y * outG)))) * voiceFade;
    }

    if (s.stages == 0) {                    // vocals: a 4:1 compressor, then level to make up for it
        const float amount = now[P_DRIVE], thr = lin(-8 - 2.6f * amount);
        for (int i = 0; i < n; i++) { float a = fabsf(buf[i]); compEnv = a > compEnv ? compEnv + (a - compEnv) * 0.02f : compEnv * 0.99985f; }
        const float to = (compEnv > thr ? powf(thr / compEnv, 0.75f) : 1) * lin(1.6f * amount), from = compGain;
        compGain += (to - compGain) * 0.25f;
        for (int i = 0; i < n; i++) buf[i] *= from + (compGain - from) * (i + 1) / n;
    }

    // Cab
    memmove(hist, hist + n, CabIr::kMax * sizeof(float));
    memcpy(hist + CabIr::kMax, buf, n * sizeof(float));
    int slot = wantSlot.load(std::memory_order_acquire), was = usedSlot;
    float cab[kChunk];
    convolve(slots[was], cab, n);
    if (slot != was) {
        float next[kChunk];
        convolve(slots[slot], next, n);
        for (int i = 0; i < n; i++) { float f = (i + 1.0f) / n; cab[i] += (next[i] - cab[i]) * f; }
        usedSlot.store(slot, std::memory_order_release);
    }

    // Tremolo, then a delay whose repeats get darker. The delay time glides, like tape.
    {
        const float depth = now[P_TREM] / 10 * 0.95f, step = now[P_TREMHZ] / kFs;
        const float w = now[P_DELAY] / 10, wetTo = w * w * 0.9f, fbTo = now[P_REPEATS] / 10 * 0.85f, to = now[P_DELAYMS] * kFs / 1000;
        for (int i = 0; i < n; i++) {
            tremDepth += (depth - tremDepth) * 0.002f;
            tremPhase += step;
            if (tremPhase >= 1) tremPhase -= 1;
            // A cosine from a parabola pair: smooth, cheap, exact at the ends.
            float t = tremPhase < 0.5f ? tremPhase * 4 - 1 : 3 - tremPhase * 4, c = t * (1.5f - 0.5f * t * t);
            float x = cab[i] * (1 - tremDepth * (0.5f + 0.5f * c));
            echoTime += (to - echoTime) * 0.0002f;
            echoWet += (wetTo - echoWet) * 0.002f;
            echoFb += (fbTo - echoFb) * 0.002f;
            int k = (int)echoTime;
            float f = echoTime - k, a = echo[(echoPos - k) & (kEcho - 1)], b = echo[(echoPos - k - 1) & (kEcho - 1)];
            echoTone += (a + (b - a) * f - echoTone) * 0.35f;
            echo[echoPos] = x + echoTone * echoFb;
            echoPos = (echoPos + 1) & (kEcho - 1);
            cab[i] = x + echoTone * echoWet;
        }
    }

    // Reverb: two diffusers into four damped delay lines that feed each other.
    static const int len[kLines] = {1433, 1801, 2141, 2539}, apLen[2] = {211, 347};
    static const float fb[kLines] = {0.880f, 0.852f, 0.826f, 0.797f};    // about 1.6 seconds
    const float bypassTo = bypass ? 1 : 0;
    for (int i = 0; i < n; i++) {
        float x = pre[prePos];
        pre[prePos] = revHp.run(cab[i]);
        prePos = (prePos + 1) % kPre;
        for (int k = 0; k < 2; k++) {
            float d = ap[k][(lp - apLen[k]) & 511], v = x + 0.6f * d;
            ap[k][lp & 511] = v;
            x = d - 0.6f * v;
        }
        float o[kLines], sum = 0;
        for (int k = 0; k < kLines; k++) {
            damp[k] += (lines[k][(lp - len[k]) & (kLineMax - 1)] - damp[k]) * 0.42f;
            o[k] = damp[k] * fb[k];
            sum += o[k];
        }
        for (int k = 0; k < kLines; k++) lines[k][lp & (kLineMax - 1)] = x * 0.5f + o[k] - 0.5f * sum;
        lp = (lp + 1) & 0xFFFF;

        bypassMix += (bypassTo - bypassMix) * 0.01f;
        wetG += (wet - wetG) * glide;
        dryG += (dry - dryG) * glide;
        levG += (levelLin - levG) * glide;
        float amp = cab[i] * dryG, keep = 1 - bypassMix, th = thru[i] * bypassMix;
        float l = ((amp + wetG * (o[0] + o[2])) * keep + th) * levG;
        float r = ((amp + wetG * (o[1] + o[3])) * keep + th) * levG;

        limiter.run(l, r);
        L[i] = l;
        R[i] = r;
    }
    gateGain = gate;
    reduction = limiter.gain;
}
