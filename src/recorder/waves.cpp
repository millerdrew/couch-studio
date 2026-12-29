#include "waves.h"
#include <stdlib.h>
#include <unistd.h>
#include <algorithm>
#include <thread>

void Waves::startThread() { std::thread([this] { loop(); }).detach(); }

PeaksPtr Waves::get(const Take& t, int slot) {
    const Track& k = t.track[slot];
    if (!k.used || k.frames <= 0) return nullptr;
    std::string id = key(t, slot);
    std::lock_guard<std::mutex> l(m);
    auto it = known.find(id);
    if (it != known.end()) return it->second;
    if (known.size() > 64) { known.clear(); jobs.clear(); }     // small, and quick to read again
    auto p = std::make_shared<Peaks>((size_t)((k.frames + Peaks::kStep - 1) / Peaks::kStep));
    known[id] = p;
    jobs.push_back({id, trackPath(t.dir, slot, true), p});
    return p;
}

void Waves::put(const Take& t, int slot, PeaksPtr p) {
    std::lock_guard<std::mutex> l(m);
    known[key(t, slot)] = p;
}

void Waves::loop() {
    std::vector<int16_t> s(Peaks::kStep * 16 * 2);
    for (;;) {
        Job j;
        {
            std::lock_guard<std::mutex> l(m);
            if (!jobs.empty()) { j = jobs.back(); jobs.pop_back(); }    // the newest request is the one on screen
        }
        if (!j.peaks) { usleep(20000); continue; }
        WavIn w;
        if (!w.open(j.path) || w.ch != 2) continue;
        const int total = (int)j.peaks->v.size();
        for (int i = 0; i < total && j.peaks.use_count() > 1;) {
            while (pause) usleep(20000);
            int n = w.read((int64_t)i * Peaks::kStep, s.data(), Peaks::kStep * 16);
            if (n <= 0) break;
            for (int at = 0; at < n && i < total; at += Peaks::kStep, i++) {
                int top = 0;
                for (int k = at * 2; k < std::min(n, at + Peaks::kStep) * 2; k++) top = std::max(top, abs((int)s[k]));
                j.peaks->v[i].store(Peaks::scale(top), std::memory_order_relaxed);
            }
            j.peaks->ready.store(i, std::memory_order_release);
            usleep(500);                                // leaves room for playback
        }
    }
}
