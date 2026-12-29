// Takes on disk. Portable; never called from the audio thread.
//   <base>/takes/Take 001/track1-dry.wav   what came out of the guitar, mono
//                         track1-amp.wav   what you heard, stereo
//                         take.txt         tempo, volumes, mutes, sound names
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <string>
#include <vector>

static const int kTracks = 4;
struct Track { bool used = false, mute = false; float db = 0; std::string sound; int64_t frames = 0; };
struct Take {
    std::string name, dir;
    int bpm = 100, beats = 4;
    Track track[kTracks];
    int used() const { int n = 0; for (auto& t : track) n += t.used; return n; }
    int freeSlot() const { for (int i = 0; i < kTracks; i++) if (!track[i].used) return i; return -1; }
    int64_t frames() const { int64_t m = 0; for (auto& t : track) if (t.used && t.frames > m) m = t.frames; return m; }
};

std::string trackPath(const std::string& dir, int slot, bool amp);
std::vector<Take> scanTakes(const std::string& base);           // oldest first
std::string newTakeName(const std::vector<Take>& takes);        // the number after the highest one
bool saveTake(const Take& t);                                   // take.txt, replaced in one step
bool deleteTrack(Take& t, int slot, std::string* error);        // removes only this app's files
bool deleteTake(const Take& t, std::string* error);
bool replaceFile(const std::string& path, const std::string& text);

// 16-bit 48 kHz WAV, written as it is recorded. The header is refreshed as it grows, so a crash leaves a playable file.
struct WavOut {
    FILE* f = nullptr;
    int ch = 1;
    int64_t frames = 0, headerAt = 0;
    bool open(const std::string& path, int channels);           // fails if the file exists
    bool write(const int16_t* s, int n);
    bool header();
    bool close();
};
struct WavIn {
    FILE* f = nullptr;
    int ch = 1;
    int64_t frames = 0, at = 0;
    long data = 0;
    bool open(const std::string& path);                         // 16-bit 48 kHz only
    int read(int64_t from, int16_t* s, int n);
    void close();
    ~WavIn() { close(); }
};
