// Waveform outlines for the screen, read from the takes by a background thread. Nothing is written to disk.
#pragma once
#include <stdint.h>
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include "takes.h"

struct Peaks {
    static const int kStep = 960;                       // 50 values a second, each the loudest sample of 20 ms
    std::vector<std::atomic<uint8_t>> v;
    std::atomic<int> ready{0};
    explicit Peaks(size_t n) : v(n) {}
    static uint8_t scale(int loudest) { return (uint8_t)(loudest > 32767 ? 255 : loudest >> 7); }
    int loudest(int64_t from, int64_t to) const {       // frames
        int m = 0, a = (int)(from / kStep), b = (int)((to + kStep - 1) / kStep), n = ready.load(std::memory_order_acquire);
        for (int i = a < 0 ? 0 : a; i < b && i < n; i++) { int x = v[i].load(std::memory_order_relaxed); if (x > m) m = x; }
        return m;
    }
};
typedef std::shared_ptr<Peaks> PeaksPtr;

class Waves {
public:
    void startThread();
    PeaksPtr get(const Take& t, int slot);              // fills in over time; null for an empty track
    void put(const Take& t, int slot, PeaksPtr p);      // just recorded, so already known
    std::atomic<bool> pause{false};                     // set while recording, to leave the disk alone
private:
    struct Job { std::string key, path; PeaksPtr peaks; };
    static std::string key(const Take& t, int slot) { return t.dir + "/" + std::to_string(slot) + "/" + std::to_string(t.track[slot].frames); }
    void loop();
    std::mutex m;
    std::map<std::string, PeaksPtr> known;
    std::vector<Job> jobs;
};
