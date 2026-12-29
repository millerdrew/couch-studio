// Timestamped log. Every line is flushed to disk so it survives a crash.
// Safe to call from several threads.
// NOT real-time safe: never call from an audio thread.
#pragma once
#include <deque>
#include <mutex>
#include <string>

struct Log {
    bool open(const char* prefix);  // tries /data first, then USB sticks
    void line(const char* fmt, ...) __attribute__((format(printf, 2, 3)));
    std::string path;               // empty if no location was writable
    std::string base;               // .../couch-recorder, empty if not writable
    std::string openErrors;         // why each failed location failed
    std::deque<std::string> recent; // for the screen
    std::deque<std::string> snapshot() { std::lock_guard<std::mutex> l(m); return recent; }
private:
    std::mutex m;
    int fd = -1;
};
extern Log g_log;
