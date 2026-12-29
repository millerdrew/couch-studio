#include "session.h"
#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <vector>

void Session::startThread() {
    for (int k = 0; k < 2; k++) for (int i = 0; i < 2400; i++)
        beat[k][i] = 0.6f * sinf(i * (k ? 1760 : 1175) * 2 * (float)M_PI / 48000) * expf(-i / 350.0f) * std::min(1.0f, i / 24.0f);
    for (int i = 0; i < kBurst; i++) {
        float x = (i - kBurst / 2) / 80.0f;
        burst[i] = 0.8f * sinf(i * 1500 * 2 * (float)M_PI / 48000) * expf(-x * x);
    }
    std::thread([this] { diskThread(); }).detach();
}

bool Session::begin(const Job& j) {
    if (phase != IDLE || haveResult) return false;
    job = j;
    stopReq = false;
    shownPos = j.start;                     // not the last job's position
    phase.store(PREPARING, std::memory_order_release);
    return true;
}

bool Session::takeResult(std::string* text, bool* ok) {
    if (!haveResult.load(std::memory_order_acquire) || phase != IDLE) return false;
    *text = result.text;
    *ok = result.ok;
    haveResult = false;
    return true;
}

int64_t Session::countIn() const {
    return job.kind == RECORD && job.click != CLICK_OFF ? (int64_t)llrint(job.countBars * job.beats * 48000.0 * 60 / job.bpm) : 0;
}

// ---------- audio thread ----------

void Session::process(const float* in, float* l, float* r, int n) {
    amp.process(in, l, r, n);
    int p = phase.load(std::memory_order_acquire);
    if (p == READY) {
        t = job.kind == CALIBRATE ? 0 : job.start - countIn();
        calPos = 0;
        shownPos = t;
        phase = p = RUNNING;
    }
    if (p != RUNNING) liveLevel(l, r, n);
    if (p == RUNNING) {
        bool last = stopReq || overflow || diskError;
        run(in, l, r, n, last);
        t += n;
        shownPos = t;
        if (job.kind == PLAY && t >= longest) last = true;
        if (job.kind == RECORD && t - job.latency >= kMaxFrames) last = true;
        if (job.kind == CALIBRATE && calPos >= kCal) last = true;
        if (last) phase.store(FINISHING, std::memory_order_release);     // the rings now belong to the disk thread
    }
    for (int i = 0; i < n; i++) limiter.run(l[i], r[i]);
}

void Session::put(Writer& w, int ch, float a, float b) {
    int64_t h = w.head.load(std::memory_order_relaxed);
    if (h - w.tail.load(std::memory_order_acquire) >= kOut) { overflow = true; return; }
    auto q = [](float v) { return (int16_t)lrintf((v > 1 ? 1 : v < -1 ? -1 : v) * 32767); };
    int64_t i = (h & (kOut - 1)) * ch;
    w.s[i] = q(a);
    if (ch == 2) w.s[i + 1] = q(b);
    w.head.store(h + 1, std::memory_order_release);
}

void Session::liveLevel(float* l, float* r, int n) {
    const float to = hearLive ? 1 : 0;
    for (int i = 0; i < n; i++) { live += (to - live) * 0.002f; l[i] *= live; r[i] *= live; }
}

void Session::run(const float* in, float* l, float* r, int n, bool last) {
    if (job.kind == CALIBRATE) {
        for (int i = 0; i < n; i++) {
            int64_t p = t + i - kCalEvery;
            int k = (int)(p / kCalEvery), at = (int)(p % kCalEvery);
            l[i] = r[i] = p >= 0 && k < kCalClicks && at < kBurst ? burst[at] : 0;       // the guitar is silent: no feedback
            if (calPos < kCal) cal[calPos++] = in[i];
        }
        return;
    }
    if (job.kind == RECORD) {
        const int64_t dry = t - job.latency, wet = dry - Amp::kTaps;                     // the amp's own delay
        for (int i = 0; i < n && !overflow; i++) {
            // Starting part-way in, a 5 ms fade avoids a click after the silence.
            int64_t a = dry + i - job.start, b = wet + i - job.start;
            float fa = job.start && a < 240 ? a / 240.0f : 1, fb = job.start && b < 240 ? b / 240.0f : 1;
            if (a >= 0) put(wr[0], 1, in[i] * fa, 0);
            if (b >= 0) put(wr[1], 2, l[i] * fb, r[i] * fb);
        }
    }
    liveLevel(l, r, n);
    for (int k = 0; k < kTracks; k++) {
        Reader& d = rd[k];
        if (!d.len) continue;
        const int64_t head = d.head.load(std::memory_order_acquire);
        const float to = trackGain[k];
        bool late = false;
        for (int i = 0; i < n; i++) {
            int64_t p = t + i;
            d.gain += (to - d.gain) * 0.005f;
            if (p < 0 || p >= d.len) continue;
            if (p >= head) { late = true; continue; }
            float g = d.gain * (last ? 1 - (i + 1.0f) / n : 1) / 32768;
            const int16_t* s = d.s + (p & (kIn - 1)) * 2;
            l[i] += s[0] * g;
            r[i] += s[1] * g;
        }
        if (late) diskLate++;
        d.tail.store(std::max<int64_t>(t + n, 0), std::memory_order_release);
    }
    if (job.click != CLICK_OFF) {
        const double every = 48000.0 * 60 / job.bpm;
        const float g = clickGain;
        for (int i = 0; i < n; i++) {
            // A count-in leads up to the start point; a running metronome keeps to the song.
            int64_t p = t + i - (job.click == CLICK_COUNT_IN ? job.start : 0);
            if (p >= 0 && job.click == CLICK_COUNT_IN) break;
            int64_t b = (int64_t)floor(p / every);
            // The beat's first sample, found the same way each time so it never wobbles.
            int64_t first = (int64_t)ceil(b * every);
            int64_t at = p - first;
            if (at >= 2400) continue;
            float v = beat[((b % job.beats) + job.beats) % job.beats == 0][at] * g * (last ? 1 - (i + 1.0f) / n : 1);
            l[i] += v;
            r[i] += v;
        }
    }
}

// ---------- disk thread ----------

void Session::diskThread() {
    for (;;) {
        int p = phase.load(std::memory_order_acquire);
        if (p == PREPARING) {
            result.text.clear();
            result.diskText.clear();
            result.ok = true;
            result.frames = result.latency = 0;
            if (job.kind == EXPORT) {
                progress = 0;
                result.ok = exportTake(&result.text);
            } else if (prepare(&result.text)) {
                phase.store(READY, std::memory_order_release);
                continue;
            } else result.ok = false;
            haveResult = true;
            phase.store(IDLE, std::memory_order_release);
        } else if (p == READY || p == RUNNING) {
            fill();
            if (job.kind == RECORD && !diskError && !drain()) {
                result.diskText = strerror(errno);
                diskError = true;           // the audio thread ends the recording
            }
        } else if (p == FINISHING) {
            finish();
            haveResult = true;
            phase.store(IDLE, std::memory_order_release);
        }
        usleep(5000);
    }
}

bool Session::prepare(std::string* error) {
    overflow = false;
    diskError = false;
    longest = 0;
    for (int k = 0; k < kTracks; k++) {
        Reader& d = rd[k];
        d.file.close();
        d.head = d.tail = std::max<int64_t>(0, job.start - countIn());
        d.len = 0; d.gain = 0;
        if (job.kind == CALIBRATE || !job.take.track[k].used || (job.kind == RECORD && k == job.slot)) continue;
        if (!d.file.open(trackPath(job.take.dir, k, true)) || d.file.ch != 2) continue;
        d.len = d.file.frames;
        longest = std::max(longest, d.len);
    }
    if (job.kind == PLAY && !longest) { *error = "Nothing to play"; return false; }
    fill();
    if (job.kind == RECORD) {
        for (Writer& w : wr) { w.head = 0; w.tail = 0; }
        for (int i = 0; i < 2; i++) if (!wr[i].file.open(trackPath(job.take.dir, job.slot, i), i + 1)) {
            *error = std::string("CANNOT RECORD: ") + strerror(errno);
            if (wr[i].file.f) { wr[i].file.close(); unlink(trackPath(job.take.dir, job.slot, i).c_str()); }
            if (i) { wr[0].file.close(); unlink(trackPath(job.take.dir, job.slot, false).c_str()); }
            return false;
        }
        peakTop = 0;
        if (!pad()) {
            *error = std::string("CANNOT RECORD: ") + strerror(errno);
            for (int i = 0; i < 2; i++) { wr[i].file.close(); unlink(trackPath(job.take.dir, job.slot, i).c_str()); }
            return false;
        }
    }
    return true;
}

// Silence up to the start point, so every track in a take begins at zero.
bool Session::pad() {
    static const int16_t none[8192 * 2] = {};
    for (int64_t p = 0; p < job.start; p += 8192) {
        int n = (int)std::min<int64_t>(8192, job.start - p);
        if (!wr[0].file.write(none, n) || !wr[1].file.write(none, n)) return false;
        addPeaks(none, p, n);
    }
    return true;
}

void Session::addPeaks(const int16_t* s, int64_t at, int n) {
    if (!job.peaks) return;
    for (int i = 0; i < n; i++) {
        peakTop = std::max(peakTop, std::max(abs((int)s[i * 2]), abs((int)s[i * 2 + 1])));
        int64_t k = (at + i) / Peaks::kStep;
        if ((at + i) % Peaks::kStep == Peaks::kStep - 1 && k < (int64_t)job.peaks->v.size()) {
            job.peaks->v[k].store(Peaks::scale(peakTop), std::memory_order_relaxed);
            job.peaks->ready.store((int)k + 1, std::memory_order_release);
            peakTop = 0;
        }
    }
}

void Session::fill() {
    for (Reader& d : rd) {
        if (!d.len) continue;
        for (;;) {
            // If the disk fell behind, carry on from where playback is now.
            int64_t tail = d.tail.load(std::memory_order_acquire), next = std::max(d.head.load(std::memory_order_relaxed), tail);
            int room = (int)(kIn - (next - tail)), at = (int)(next & (kIn - 1));
            int n = std::min(std::min(8192, kIn - at), room);
            if (next + n > d.len) n = (int)(d.len - next);
            if (n <= 0 || (room < 8192 && next + n < d.len)) break;
            int got = d.file.read(next, d.s + at * 2, n);
            if (got < n) memset(d.s + (at + got) * 2, 0, (n - got) * 4);
            d.head.store(next + n, std::memory_order_release);
        }
    }
}

bool Session::drain() {
    for (Writer& w : wr) for (;;) {
        int64_t tail = w.tail.load(std::memory_order_relaxed);
        int at = (int)(tail & (kOut - 1)), n = (int)std::min<int64_t>(std::min(16384, kOut - at), w.head.load(std::memory_order_acquire) - tail);
        if (n <= 0) break;
        int64_t was = w.file.frames;
        if (!w.file.write(w.s + at * w.file.ch, n)) return false;
        if (w.file.ch == 2) addPeaks(w.s + at * 2, was, n);
        w.tail.store(tail + n, std::memory_order_release);
    }
    return true;
}

void Session::finish() {
    for (Reader& d : rd) d.file.close();
    if (job.kind == CALIBRATE) {
        if (calPos >= kCal) calibrateResult(); else { result.ok = false; result.text = "Timing test cancelled"; }
        return;
    }
    if (job.kind != RECORD) return;
    bool ok = !diskError && drain();
    if (!ok && result.diskText.empty()) result.diskText = strerror(errno);
    if (ok) {                               // the amp file runs a hair shorter; make them the same length
        static const int16_t none[Amp::kTaps * 2] = {};
        int gap = (int)(wr[0].file.frames - wr[1].file.frames);
        if (gap > 0 && gap <= Amp::kTaps) ok = wr[1].file.write(none, gap);
    }
    int64_t frames = std::min(wr[0].file.frames, wr[1].file.frames);
    for (int i = 0; i < 2; i++) if (!wr[i].file.close()) { ok = false; if (result.diskText.empty()) result.diskText = strerror(errno); }
    if (frames - job.start < 4800) {                    // stopped during the count-in
        for (int i = 0; i < 2; i++) unlink(trackPath(job.take.dir, job.slot, i).c_str());
        frames = 0;
    }
    result.frames = frames;
    result.ok = ok && !overflow && frames > 0;
    if (!ok) result.text = "DISK PROBLEM, recording stopped: " + result.diskText + (frames ? ". Kept what was saved." : "");
    else if (overflow) result.text = "The disk was too slow. Kept the part before the gap.";
    else if (!frames) result.text = "Nothing recorded";
}

// Finds the test sound in the recording. Averaging the repeats hides noise; each repeat must also agree.
void Session::calibrateResult() {
    const int maxLag = 20000;               // 417 ms; the sounds are 500 ms apart
    auto find = [&](const std::vector<float>& x, double* quality) {
        double best = 0, sum = 0;
        int at = 0;
        for (int lag = 0; lag + kBurst <= (int)x.size(); lag++) {
            double c = 0, s = 0;            // two phases a quarter wave apart, so polarity and phase don't matter
            for (int i = 0; i < kBurst - 8; i++) { c += x[lag + i] * burst[i]; s += x[lag + i + 8] * burst[i]; }
            double e = c * c + s * s;
            sum += e;
            if (e > best) { best = e; at = lag; }
        }
        *quality = best / (sum / x.size() + 1e-20);
        return at;
    };
    std::vector<float> mean(maxLag + kBurst);
    for (int k = 0; k < kCalClicks; k++) for (size_t i = 0; i < mean.size(); i++) mean[i] += cal[(k + 1) * kCalEvery + i] / kCalClicks;
    double q, loud = 0;
    int lag = find(mean, &q), agree = 0;
    for (int i = 0; i < kBurst; i++) loud = std::max(loud, (double)fabsf(mean[lag + i]));
    for (int k = 0; k < kCalClicks; k++) {
        double qk;
        int from = std::max(0, lag - 1000);
        std::vector<float> one(cal + (k + 1) * kCalEvery + from, cal + (k + 1) * kCalEvery + std::min(lag + 1000, maxLag) + kBurst);
        agree += abs(find(one, &qk) + from - lag) <= 48;
    }
    result.latency = lag + 4;               // centre of the two phases
    result.ok = q > 40 && agree >= 6 && loud > 0.0002;
    char b[160];
    snprintf(b, sizeof b, "%s (%.1f ms, %d of 8 agree, strength %.0f, level %.0f dBFS)", result.ok ? "Timing measured" : "Could not hear the test sound clearly",
             result.latency / 48.0, agree, q, 20 * log10(loud + 1e-9));
    result.text = b;
}

bool Session::exportTake(std::string* text) {
    const Take& tk = job.take;
    std::string roots[] = {"/mnt/usb0", "/mnt/usb1", job.exportBase}, dir, why;
    for (int i = 0; i < 3 && dir.empty(); i++) {
        std::string a = roots[i] + (i < 2 ? "/Couch Recorder" : "/exports"), b = a + "/" + tk.name;
        mkdir(a.c_str(), 0777);
        // Never overwrites: takes the first name that mkdir can create. access() did not see existing folders on the PS4.
        int rc = mkdir(b.c_str(), 0777);
        for (int k = 2; rc && errno == EEXIST && k < 1000; k++) rc = mkdir((b = a + "/" + tk.name + " (" + std::to_string(k) + ")").c_str(), 0777);
        if (rc == 0) dir = b;
        else why += roots[i] + ": " + strerror(errno) + "  ";
    }
    if (dir.empty()) { *text = "EXPORT FAILED: " + why; return false; }
    const int kN = 4096;
    std::vector<int16_t> s(kN * 2), m(kN * 2);
    int64_t total = 1, done = 0;
    for (auto& t : tk.track) if (t.used) total += t.frames * 3;
    auto fail = [&](const std::string& what) { *text = "EXPORT FAILED at " + what + ": " + strerror(errno); return false; };
    for (int k = 0; k < kTracks; k++) for (int amp = 0; amp < 2; amp++) {
        WavIn in;
        if (!tk.track[k].used || !in.open(trackPath(tk.dir, k, amp))) continue;
        std::string name = tk.name + " - Track " + std::to_string(k + 1) + (amp ? " Amp.wav" : " Dry.wav");
        WavOut out;
        if (!out.open(dir + "/" + name, in.ch)) return fail(name);
        for (int64_t p = 0; p < in.frames; p += kN) {
            int n = in.read(p, s.data(), kN);
            if (n < std::min<int64_t>(kN, in.frames - p) || !out.write(s.data(), n)) { fail(name); out.close(); return false; }
            done += n;
            progress = (int)(done * 100 / total);
        }
        if (!out.close()) return fail(name);
    }
    WavIn in[kTracks];
    int64_t len = 0;
    float gain[kTracks];
    for (int k = 0; k < kTracks; k++) {
        const Track& t = tk.track[k];
        if (t.used && !t.mute && in[k].open(trackPath(tk.dir, k, true)) && in[k].ch == 2) len = std::max(len, in[k].frames);
        gain[k] = powf(10, t.db / 20) / 32768;
    }
    WavOut mix;
    Limiter lim;
    if (len) {
        if (!mix.open(dir + "/" + tk.name + " - Mix.wav", 2)) return fail("the mix");
        std::vector<float> f(kN * 2);
        for (int64_t p = 0; p < len; p += kN) {
            int most = (int)std::min<int64_t>(kN, len - p);
            std::fill(f.begin(), f.end(), 0.0f);
            for (int k = 0; k < kTracks; k++) {
                if (!in[k].f || p >= in[k].frames) continue;
                int n = in[k].read(p, s.data(), most);
                for (int i = 0; i < n * 2; i++) f[i] += s[i] * gain[k];
            }
            for (int i = 0; i < most; i++) {
                lim.run(f[i * 2], f[i * 2 + 1]);
                m[i * 2] = (int16_t)lrintf(f[i * 2] * 32767);
                m[i * 2 + 1] = (int16_t)lrintf(f[i * 2 + 1] * 32767);
            }
            if (!mix.write(m.data(), most)) { fail("the mix"); mix.close(); return false; }
            progress = (int)std::min<int64_t>(99, (done + p) * 100 / total);
        }
        if (!mix.close()) return fail("the mix");
    }
    progress = 100;
    *text = "Exported to " + dir;
    return true;
}
