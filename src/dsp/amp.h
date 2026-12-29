// Guitar amp simulator. Portable C++: no PS4 headers, no files, no locks, and process() never allocates.
// All code here was written for this project. The biquad formulas are the public RBJ Audio EQ Cookbook ones.
//
// guitar -> gate -> input gain -> 8x oversampled drive -> 3-band EQ -> cab IR -> tremolo -> delay -> reverb -> level -> limiter
#pragma once
#include <stdint.h>
#include <atomic>

enum AmpParam { P_GATE, P_GAIN, P_DRIVE, P_BASS, P_MID, P_TREBLE, P_REVERB, P_LEVEL,
                P_DELAY, P_DELAYMS, P_REPEATS, P_TREM, P_TREMHZ, P_COUNT };
enum AmpVoice { VOICE_CLEAN, VOICE_CRUNCH, VOICE_HIGH, VOICE_VOCAL, VOICE_COUNT };
static const int kGuitarVoices = 3;         // VOICE_VOCAL has a compressor where the others have drive
struct ParamInfo { const char* name; const char* unit; float min, max, step; };
extern const ParamInfo kParams[P_COUNT];    // gate at its minimum is off; drive and reverb are 0 to 10
struct Preset { const char* name; AmpVoice voice; int cab; float value[P_COUNT]; };
extern const Preset kPresets[VOICE_COUNT];

struct Biquad {
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    float run(float x) { float y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; }
    void set(double B0, double B1, double B2, double A0, double A1, double A2);
    void lowpass(double fs, double f, double q);
    void highpass(double fs, double f, double q);
    void peak(double fs, double f, double q, double db);
    void lowShelf(double fs, double f, double db);
    void highShelf(double fs, double f, double db);
};

struct CabIr {
    static const int kMax = 2048;           // 43 ms at 48 kHz
    float h[kMax] = {};
    int len = 0;                            // 0: no cab
};
enum { CAB_OFF, CAB_1X12, CAB_4X12, CAB_BUILTIN };
void makeCab(int which, CabIr* out);        // synthesised from filters and echoes; no recorded IR is used
void finishCab(CabIr* ir);                  // fades the end and evens out loudness

// Clamps at once, holds, then lets go slowly. Nothing passes -1 dBFS. Adds no delay.
struct Limiter {
    float gain = 1;
    int hold = 0;
    void run(float& l, float& r) {
        const float ceiling = 0.891f, a = l < 0 ? -l : l, b = r < 0 ? -r : r, p = a > b ? a : b;
        if (p * gain > ceiling) { gain = ceiling / p; hold = 480; }
        else if (hold > 0) hold--;
        else gain += (1 - gain) * 0.0003f;
        l *= gain;
        r *= gain;
    }
};

class Amp {
public:
    static const int kFs = 48000, kOs = 8, kTaps = 16, kChunk = 32;
    Amp();
    // Control thread.
    void set(int param, float v) { target[param] = v; }
    float get(int param) const { return target[param]; }
    void setVoice(AmpVoice v) { voice = v; }
    void load(const Preset& p);             // everything but the cab
    bool setCab(const CabIr& ir);           // false: the last change is still being picked up, try again
    std::atomic<bool> bypass{false};        // clean pass-through, still limited
    // Audio thread.
    void process(const float* in, float* left, float* right, int n);    // samples are -1 to 1

    std::atomic<float> gateGain{0}, reduction{1};                       // for the screen
    static float latencyMs() { return kTaps * 1000.0f / kFs; }          // from the oversampling filters
private:
    void chunk(const float* in, float* l, float* r, int n);
    void retune(bool all);
    std::atomic<float> target[P_COUNT];
    std::atomic<int> voice{VOICE_CLEAN};
    float now[P_COUNT];
    int nowVoice = -1;
    float gainLin = 1, driveLin = 1, makeup = 1, levelLin = 1, wet = 0, dry = 1;
    float inG = 1, outG = 1, wetG = 0, dryG = 1, levG = 1;   // the same, gliding sample by sample
    float voiceFade = 1, bypassMix = 0;
    // gate
    Biquad gateHp;
    float env = 0, gate = 0;
    int hold = 0;
    // drive
    float fir[kOs * kTaps], phase[kOs][kTaps], upHist[kTaps * 2] = {}, downHist[kOs * kTaps * 2] = {};
    int upPos = 0, downPos = 0;
    Biquad tight, bite, inter[3], dcOut;
    float dcX[3] = {}, dcY[3] = {};
    Biquad bass, mid, treble;
    float compEnv = 0, compGain = 1;
    // cab
    CabIr slots[2];
    std::atomic<int> wantSlot{0};
    std::atomic<int> usedSlot{0};
    float hist[CabIr::kMax + kChunk] = {};
    void convolve(const CabIr& ir, float* out, int n) const;
    // reverb
    static const int kLines = 4, kLineMax = 4096, kPre = 480;
    float lines[kLines][kLineMax] = {}, damp[kLines] = {}, ap[2][512] = {}, pre[kPre] = {};
    int lp = 0, prePos = 0;
    Biquad revHp;
    // tremolo and delay
    static const int kEcho = 65536;         // 1.36 s
    float echo[kEcho] = {}, echoTime = 0, echoWet = 0, echoFb = 0, echoTone = 0, tremDepth = 0, tremPhase = 0;
    int echoPos = 0;
    Limiter limiter;
    float dryDelay[64] = {};
    int dryPos = 0;
};
