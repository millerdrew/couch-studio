// The multitrack recorder. Audio thread: process(). Disk thread: everything with files. Screen thread: the rest.
// They meet in one atomic, `phase`, and in lock-free rings; process() never locks, allocates, logs or touches files.
//
// Timing: when a block is mixed, the guitar samples beside it were played to sound that left the app `latency`
// samples ago. So a recorded sample is filed that much earlier, and overdubs line up with what you heard.
#pragma once
#include <stdint.h>
#include <atomic>
#include <string>
#include <thread>
#include "../dsp/amp.h"
#include "takes.h"
#include "waves.h"

class Session {
public:
    enum Phase { IDLE, PREPARING, READY, RUNNING, FINISHING };
    enum Kind { PLAY, RECORD, CALIBRATE, EXPORT };
    enum Click { CLICK_OFF, CLICK_COUNT_IN, CLICK_ON };
    struct Job {
        Kind kind = PLAY;
        Take take;
        int slot = 0;                       // RECORD: the track to write
        int latency = 0;                    // samples, see above
        int64_t start = 0;                  // PLAY, RECORD: where on the timeline; a recording is silent before it
        PeaksPtr peaks;                     // RECORD, optional: filled with the waveform as it is written
        int bpm = 100, beats = 4, countBars = 1;
        Click click = CLICK_COUNT_IN;
        std::string exportBase;             // EXPORT: used when no USB stick can be written
    };
    static const int kMaxFrames = 48000 * 60 * 30;      // 30 minutes

    explicit Session(Amp& a) : amp(a) { for (auto& g : trackGain) g = 1; }
    void startThread();
    // Screen thread
    bool begin(const Job& j);               // false if busy
    void stop() { stopReq = true; }
    bool idle() const { return phase == IDLE; }
    Phase state() const { return (Phase)phase.load(); }
    Kind kind() const { return job.kind; }
    bool takeResult(std::string* text, bool* ok);       // true once after each job
    int64_t position() const { return shownPos; }       // before job.start during the count-in, and may be negative
    int64_t startedAt() const { return job.start; }
    std::atomic<float> trackGain[kTracks];
    std::atomic<float> clickGain{0.5f};
    std::atomic<bool> hearLive{true};       // false: the input is recorded but not played
    std::atomic<uint32_t> diskLate{0};      // playback blocks that the disk did not deliver in time
    std::atomic<int> progress{0};           // EXPORT, percent
    int64_t recordedFrames() const { return result.frames; }    // valid after takeResult
    int measuredLatency() const { return result.latency; }      // CALIBRATE

    // Audio thread
    void process(const float* in, float* l, float* r, int n);

private:
    static const int kIn = 131072, kOut = 262144;       // 2.7 s per playing track, 5.5 s for the one being recorded
    static const int kCal = 48000 * 5, kCalClicks = 8, kCalEvery = 24000, kBurst = 480;
    struct Reader {
        int16_t s[kIn * 2];
        std::atomic<int64_t> head{0}, tail{0};
        int64_t len = 0;
        float gain = 0;                     // audio thread
        WavIn file;
    } rd[kTracks];
    struct Writer {
        int16_t s[kOut * 2];
        std::atomic<int64_t> head{0}, tail{0};
        WavOut file;
    } wr[2];                                // dry, amp

    void diskThread();
    int64_t countIn() const;                // frames before job.start
    bool pad();
    void addPeaks(const int16_t* s, int64_t at, int n);
    bool prepare(std::string* error);
    void fill();
    bool drain();
    void finish();
    void calibrateResult();
    bool exportTake(std::string* text);
    void put(Writer& w, int ch, float a, float b);
    void run(const float* in, float* l, float* r, int n, bool last);

    Amp& amp;
    Limiter limiter;
    Job job;                                // written while IDLE, then read-only until IDLE again
    std::atomic<int> phase{IDLE};
    std::atomic<bool> stopReq{false}, haveResult{false}, overflow{false}, diskError{false};
    std::atomic<int64_t> shownPos{0};
    struct { std::string text, diskText; bool ok = false; int64_t frames = 0; int latency = 0; } result;
    int64_t t = 0, longest = 0;             // audio thread while RUNNING
    float beat[2][2400], burst[kBurst], cal[kCal];
    float live = 1;
    void liveLevel(float* l, float* r, int n);
    int calPos = 0, peakTop = 0;
};
