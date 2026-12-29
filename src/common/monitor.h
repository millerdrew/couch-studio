// Live monitoring: capture thread -> lock-free ring -> real-time audio thread -> PS4 audio output.
// Portable: the output functions are passed in, so tests/test_monitor.cpp runs it on a PC.
//
// Real-time rule: push(), render() and the audio thread's loop never lock, allocate, touch files or log.
// They only update atomics, which the screen thread reads.
#pragma once
#include <stdint.h>
#include <atomic>
#include <thread>

// sceAudioOutOpen and sceAudioOutOutput, OpenOrbis AudioOut.h. open's arguments are fixed by the caller.
struct AudioOutApi {
    int32_t (*open)(uint32_t frames);                       // 48 kHz, 16-bit stereo, main port
    int32_t (*output)(int32_t handle, const void* pcm);     // null: wait until the last block is taken
    int32_t (*close)(int32_t handle);
};

// One writer thread, one reader thread.
struct Ring {
    static const uint32_t kSize = 16384;                    // 341 ms
    int16_t data[kSize];
    std::atomic<uint64_t> head{0}, tail{0};
    int available() const { return (int)(head.load(std::memory_order_acquire) - tail.load(std::memory_order_relaxed)); }
    int write(const int16_t* s, int n, int stride) {
        uint64_t h = head.load(std::memory_order_relaxed);
        int room = (int)(kSize - (h - tail.load(std::memory_order_acquire)));
        if (n > room) n = room;
        for (int i = 0; i < n; i++) data[(h + i) % kSize] = s[i * stride];
        head.store(h + n, std::memory_order_release);
        return n;
    }
    int16_t at(int i) const { return data[(tail.load(std::memory_order_relaxed) + i) % kSize]; }
    void skip(int n) { tail.store(tail.load(std::memory_order_relaxed) + n, std::memory_order_release); }
};

class Monitor {
public:
    static const int kRate = 48000, kMaxBlock = 1024, kRecFrames = kRate * 10;
    AudioOutApi out{};
    // Optional effect, called on the audio thread. Samples are -1 to 1; must not block.
    void (*effect)(const float* in, float* left, float* right, int n) = nullptr;
    float effectMs = 0;                     // its delay, for the estimate
    void (*onThread)() = nullptr;           // called once on the audio thread (thread priority)

    // Settings. safety, gain and muted may change at any time; block and mode need stop() and start().
    std::atomic<int> safety{256};           // spare samples kept in the ring
    std::atomic<int> inputBlock{192};       // samples that arrive at once from the input
    std::atomic<float> gainDb{0};
    std::atomic<bool> muted{false};
    int block = 256;
    // SAFE queues early. FAST waits for the port, then reads the newest input. FASTEST also holds back
    // until kMarginUs before the port needs the block.
    enum Mode { SAFE, FAST, FASTEST } mode = FASTEST;
    static const int kMarginUs = 3000;       // 2000 gave 3 late blocks in 3 minutes on the PS4
    static const int kMostHoldUs = 2300;    // holding 7.7 or 18.3 ms with longer blocks halved the output rate on the PS4
    int holdUs() const {
        int us = (int)((int64_t)block * 1000000 / kRate) - kMarginUs;
        return mode != FASTEST || us < 0 ? 0 : us > kMostHoldUs ? kMostHoldUs : us;
    }

    int32_t start();                        // port handle, or the PS4's error code
    void stop();
    bool running() const { return run; }

    void push(const int16_t* s, int frames, int channels);   // capture thread; keeps channel 1
    void render(int16_t* stereo, int frames);                // audio thread

    // Counters
    std::atomic<uint32_t> underruns{0};     // the ring ran dry: raise the safety buffer
    std::atomic<uint32_t> lateBlocks{0};    // the audio thread missed the port's deadline: raise the output block
    std::atomic<uint32_t> skips{0};         // too much input had piled up and was dropped
    std::atomic<uint32_t> overflows{0}, outErrors{0};
    std::atomic<int32_t> lastError{0};
    std::atomic<int> lowest{1 << 30};       // least spare samples since last taken
    std::atomic<int> driftPpm{0}, outPeak{0}, workUs{0}, clipped{0};
    std::atomic<bool> flowing{false};
    void resetCounters();
    float bufferedMs() const { return fill * 1000 / kRate; }
    float latencyMs() const;                // estimate, excluding the TV, soundbar or wireless link
    int outRate() const;                    // measured blocks leaving the port

    // Records what is sent to the output, to check it for clicks. Same protocol as Capture's recorder.
    int16_t rec[kRecFrames * 2];            // stereo
    std::atomic<int> recState{0}, recPos{0}; // 0 idle, 1 recording, 2 full
private:
    void loop();
    Ring ring;
    std::thread thread;
    std::atomic<bool> run{false};
    int32_t port = -1;
    std::atomic<float> fill{0};
    std::atomic<int64_t> outFrames{0}, outT0{0}, outT1{0};
    // audio thread only
    double pos = 0, avg = 0, ratio = 1, learned = 0;   // learned: the lasting clock difference
    int usedTarget = -1;
    float env = 0, gain = 0, tail = 0, last = 0;
    float dry[kMaxBlock], fxL[kMaxBlock], fxR[kMaxBlock];
};
extern Monitor g_mon;
