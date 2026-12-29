#include "takes.h"
#include <dirent.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <set>
#include "../common/log.h"

std::string trackPath(const std::string& dir, int slot, bool amp) {
    return dir + "/track" + std::to_string(slot + 1) + (amp ? "-amp.wav" : "-dry.wav");
}

// access() misses existing folders on the PS4 and stat() is unproven there, so ask by opening.
static bool fileExists(const std::string& p) { FILE* f = fopen(p.c_str(), "rb"); if (f) fclose(f); return f != nullptr; }
static bool dirExists(const std::string& p) { DIR* d = opendir(p.c_str()); if (d) closedir(d); return d != nullptr; }

static int takeNumber(const char* n) {
    int v = 0, len = 0;
    return sscanf(n, "Take %d%n", &v, &len) == 1 && len == (int)strlen(n) && v > 0 ? v : 0;
}

std::vector<Take> scanTakes(const std::string& base) {
    std::vector<Take> out;
    std::string root = base + "/takes";
    std::set<std::string> names;
    if (DIR* d = opendir(root.c_str())) {
        while (dirent* e = readdir(d)) if (takeNumber(e->d_name)) names.insert(e->d_name);
        closedir(d);
    }
    // Listing folders is unproven on the PS4, so look for the first 300 by name as well.
    size_t listed = names.size();
    for (int i = 1; i <= 300; i++) {
        char n[24];
        snprintf(n, sizeof n, "Take %03d", i);
        if (dirExists(root + "/" + n)) names.insert(n);
    }
    if (names.size() != listed) g_log.line("PROBLEM: folder listing missed %d takes", (int)(names.size() - listed));
    for (const std::string& name : names) {
        Take t;
        t.name = name;
        t.dir = root + "/" + t.name;
        if (FILE* f = fopen((t.dir + "/take.txt").c_str(), "r")) {
            char line[200], word[100];
            int k, v;
            float db;
            while (fgets(line, sizeof line, f)) {
                if (sscanf(line, "bpm=%d", &v) == 1) t.bpm = std::min(240, std::max(40, v));
                else if (sscanf(line, "beats=%d", &v) == 1) t.beats = std::min(8, std::max(2, v));
                else if (sscanf(line, "track%d.volume=%f", &k, &db) == 2 && k >= 1 && k <= kTracks && db >= -40 && db <= 6) t.track[k - 1].db = db;
                else if (sscanf(line, "track%d.mute=%d", &k, &v) == 2 && k >= 1 && k <= kTracks) t.track[k - 1].mute = v != 0;
                else if (sscanf(line, "track%d.sound=%99[^\n]", &k, word) == 2 && k >= 1 && k <= kTracks) t.track[k - 1].sound = word;
            }
            fclose(f);
        }
        for (int i = 0; i < kTracks; i++) {
            WavIn w;
            if (w.open(trackPath(t.dir, i, true)) && w.ch == 2) { t.track[i].used = true; t.track[i].frames = w.frames; }
            else {                                               // a leftover file still blocks the slot, so it is never overwritten
                if (fileExists(trackPath(t.dir, i, true)) || fileExists(trackPath(t.dir, i, false))) {
                    t.track[i].used = true;
                    t.track[i].sound = "damaged file";
                }
            }
        }
        out.push_back(t);
    }
    std::sort(out.begin(), out.end(), [](const Take& a, const Take& b) { return takeNumber(a.name.c_str()) < takeNumber(b.name.c_str()); });
    return out;
}

std::string newTakeName(const std::vector<Take>& takes) {
    int top = 0;
    for (auto& t : takes) top = std::max(top, takeNumber(t.name.c_str()));
    char b[32];
    snprintf(b, sizeof b, "Take %03d", top + 1);
    return b;
}

bool replaceFile(const std::string& path, const std::string& text) {
    std::string tmp = path + ".new";
    FILE* f = fopen(tmp.c_str(), "w");
    if (!f) return false;
    bool ok = fwrite(text.data(), 1, text.size(), f) == text.size() && fflush(f) == 0 && fsync(fileno(f)) == 0;
    ok = fclose(f) == 0 && ok;
    return ok && rename(tmp.c_str(), path.c_str()) == 0;
}

bool saveTake(const Take& t) {
    std::string s = "bpm=" + std::to_string(t.bpm) + "\nbeats=" + std::to_string(t.beats) + "\n";
    for (int i = 0; i < kTracks; i++) if (t.track[i].used) {
        char b[300];
        snprintf(b, sizeof b, "track%d.volume=%.0f\ntrack%d.mute=%d\ntrack%d.sound=%s\n", i + 1, t.track[i].db, i + 1,
                 t.track[i].mute, i + 1, t.track[i].sound.c_str());
        s += b;
    }
    return replaceFile(t.dir + "/take.txt", s);
}

static bool removeFile(const std::string& p, std::string* error) {
    if (unlink(p.c_str()) == 0 || errno == ENOENT) return true;
    *error = std::string("could not delete: ") + strerror(errno);
    return false;
}

bool deleteTrack(Take& t, int i, std::string* error) {
    if (!removeFile(trackPath(t.dir, i, true), error) || !removeFile(trackPath(t.dir, i, false), error)) return false;
    t.track[i] = Track();
    return true;
}

bool deleteTake(const Take& t, std::string* error) {
    Take c = t;
    for (int i = 0; i < kTracks; i++) if (!deleteTrack(c, i, error)) return false;
    if (!removeFile(t.dir + "/take.txt", error) || !removeFile(t.dir + "/take.txt.new", error)) return false;
    if (rmdir(t.dir.c_str()) == 0) return true;
    *error = "tracks deleted, but the folder has other files, so it was kept";
    return false;
}

// ---------- WAV ----------

bool WavOut::open(const std::string& path, int channels) {
    if (fileExists(path)) { errno = EEXIST; return false; }
    f = fopen(path.c_str(), "wb");
    ch = channels;
    frames = headerAt = 0;
    return f && header();
}

bool WavOut::header() {
    uint32_t bytes = (uint32_t)(frames * ch * 2), riff = 36 + bytes, fmt = 16, rate = 48000, br = rate * ch * 2;
    uint16_t pcm = 1, c = ch, align = ch * 2, bits = 16;
    uint8_t h[44];
    memcpy(h, "RIFF", 4); memcpy(h + 4, &riff, 4); memcpy(h + 8, "WAVEfmt ", 8); memcpy(h + 16, &fmt, 4);
    memcpy(h + 20, &pcm, 2); memcpy(h + 22, &c, 2); memcpy(h + 24, &rate, 4); memcpy(h + 28, &br, 4);
    memcpy(h + 32, &align, 2); memcpy(h + 34, &bits, 2); memcpy(h + 36, "data", 4); memcpy(h + 40, &bytes, 4);
    headerAt = frames;
    return fseek(f, 0, SEEK_SET) == 0 && fwrite(h, 1, 44, f) == 44 && fseek(f, 0, SEEK_END) == 0;
}

bool WavOut::write(const int16_t* s, int n) {
    if ((int)fwrite(s, ch * 2, n, f) != n) return false;
    frames += n;
    return frames - headerAt < 96000 || (header() && fflush(f) == 0);    // every two seconds
}

bool WavOut::close() {
    if (!f) return true;
    bool ok = header() && fflush(f) == 0 && fsync(fileno(f)) == 0;
    ok = fclose(f) == 0 && ok;
    f = nullptr;
    return ok;
}

bool WavIn::open(const std::string& path) {
    close();
    f = fopen(path.c_str(), "rb");
    if (!f) return false;
    uint8_t h[12], c[8];
    auto u32 = [](const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; };
    bool fmt = false;
    if (fread(h, 1, 12, f) == 12 && !memcmp(h, "RIFF", 4) && !memcmp(h + 8, "WAVE", 4)) {
        while (fread(c, 1, 8, f) == 8) {
            uint32_t n = u32(c + 4);
            if (!memcmp(c, "fmt ", 4) && n >= 16) {
                uint8_t q[16];
                if (fread(q, 1, 16, f) != 16) break;
                ch = q[2] | q[3] << 8;
                fmt = q[0] == 1 && (ch == 1 || ch == 2) && u32(q + 4) == 48000 && q[14] == 16;
                n -= 16;
            } else if (!memcmp(c, "data", 4)) {
                data = ftell(f);
                fseek(f, 0, SEEK_END);
                long left = ftell(f) - data;
                if (!fmt || left < 0) break;
                frames = std::min<int64_t>(n, left) / (ch * 2);
                at = -1;
                return true;
            }
            if (n > 0x7FFFFFF0u || fseek(f, n + (n & 1), SEEK_CUR)) break;
        }
    }
    close();
    return false;
}

int WavIn::read(int64_t from, int16_t* s, int n) {
    if (from + n > frames) n = (int)(frames - from);
    if (!f || n <= 0) return 0;
    if (from != at && fseek(f, data + (long)(from * ch * 2), SEEK_SET)) return 0;
    int got = (int)fread(s, ch * 2, n, f);
    at = got == n ? from + n : -1;
    return got;
}

void WavIn::close() { if (f) fclose(f); f = nullptr; frames = 0; }
