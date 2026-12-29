#include "app.h"
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include "../common/capture.h"
#include "../common/log.h"
#include "../common/monitor.h"
#include "../dsp/ir_loader.h"

namespace studio {

static const int kSafety[] = {32, 64, 128, 256, 384, 512, 768, 1024, 2048}, kBlocks[] = {256, 512, 1024}, kUsb[] = {1, 2, 4, 8};
static const char* const kModes[] = {"Safe", "Fast", "Fastest"};
enum { ROW_INPUT = kTracks, ROW_ZOOM, TRACK_ROWS };                        // Tracks page, after the tracks
enum { SONG_TEMPO, SONG_CLICK, SONG_COUNT, SONG_BEATS, SONG_CLICKDB, SONG_HEAR };
static const int kZoom[] = {0, 60, 30, 10};                                // seconds across the screen; 0 is the whole take
static const char* const kZoomNames[] = {"Whole take", "1 minute", "30 seconds", "10 seconds"};
static const int kSkip = 5 * 48000;
static const char* const kClicks[] = {"Off", "Count-in only", "Always"};
static const int kAmpRows[] = {P_GATE, P_GAIN, P_DRIVE, P_BASS, P_MID, P_TREBLE, P_LEVEL};
static const int kFxRows[] = {P_REVERB, P_DELAY, P_DELAYMS, P_REPEATS, P_TREM, P_TREMHZ};

static float toDb(int peak) { return peak > 0 ? 20 * log10f(peak / 32768.0f) : -96; }
template <class T> static T clampTo(T v, T lo, T hi) { return v < lo ? lo : v > hi ? hi : v; }
static std::string clockText(int64_t frames, bool tenths) {
    bool neg = frames < 0;
    int64_t t = (neg ? -frames : frames) / 4800;
    char b[40];
    if (tenths) snprintf(b, sizeof b, "%s%d:%02d.%d", neg ? "-" : "", (int)(t / 600), (int)(t / 10 % 60), (int)(t % 10));
    else snprintf(b, sizeof b, "%d:%02d", (int)(t / 600), (int)(t / 10 % 60));
    return b;
}
static std::string dbText(float v) { char b[20]; snprintf(b, sizeof b, "%+.0f dB", v); return b; }

void App::say(const std::string& s, bool bad) {
    ui.message = s;
    ui.messageBad = bad;
    if (!s.empty()) g_log.line("%s%s", bad ? "PROBLEM: " : "", s.c_str());
}

// ---------- start and settings ----------

void App::start(const std::string& b) {
    g_mon.stop();                           // the settings below belong to a stopped port
    base = b;
    mkdir((base + "/takes").c_str(), 0777);
    waves.startThread();
    std::string irs = base + "/irs";
    mkdir(irs.c_str(), 0777);
    cabs = {{"Off", ""}, {"Open 1x12", ""}, {"Closed 4x12", ""}};
    if (DIR* d = opendir(irs.c_str())) {
        std::vector<std::string> files;
        while (dirent* e = readdir(d)) {
            std::string n = e->d_name;
            size_t k = n.size();
            if (k > 4 && n[0] != '.' && (n.compare(k - 4, 4, ".wav") == 0 || n.compare(k - 4, 4, ".WAV") == 0)) files.push_back(n);
        }
        closedir(d);
        std::sort(files.begin(), files.end());
        if (files.size() > 100) files.resize(100);
        for (auto& f : files) cabs.push_back({f.substr(0, f.size() - 4), irs + "/" + f});
    }
    for (int i = 0; i < VOICE_COUNT; i++) sounds[i] = {kPresets[i], kPresets[i].cab};
    loadSettings();
    takes = scanTakes(base);
    g_log.line("%d takes, %d cab files", (int)takes.size(), (int)cabs.size() - 3);
    pickSound(sound);
    g_mon.safety = kSafety[safety];
    g_mon.inputBlock = kUsb[usb] * 48;
    g_cap.usbMs = kUsb[usb];
    g_cap.input = input;
    session.hearLive = hear[input];
    session.clickGain = powf(10, clickDb / 20.0f);
    openPort();
    g_cap.request(route());
    say(base.empty() ? "NO WRITABLE FOLDER: recording will not work" : "Ready. Press SQUARE to record.", base.empty());
}

void App::openPort() {
    g_mon.stop();
    g_mon.block = kBlocks[block];
    portRc = g_mon.start();
    g_log.line("audio out open, %d-frame block, %s = 0x%08X", g_mon.block, kModes[g_mon.mode], (unsigned)portRc);
}

void App::saveSettings() {
    std::string s;
    char b[200];
    auto put = [&](const char* k, double v) { snprintf(b, sizeof b, "%s=%g\n", k, v); s += b; };
    put("version", 4); put("zoom", zoom); put("input", input); put("guitarSound", guitarSound); put("sound", sound); put("bpm", bpm); put("beats", beats); put("countBars", countBars); put("click", click); put("clickDb", clickDb);
    put("safety", safety); put("block", block); put("usb", usb); put("mode", g_mon.mode); put("listenMs", listen[0]); put("listenMicMs", listen[1]); put("hearGuitar", hear[0]); put("hearMic", hear[1]);
    for (int i = 0; i < VOICE_COUNT; i++) {
        for (int k = 0; k < P_COUNT; k++) { snprintf(b, sizeof b, "s%d.%s=%g\n", i, kParams[k].name, sounds[i].p.value[k]); s += b; }
        s += "s" + std::to_string(i) + ".cab=" + cabs[sounds[i].cab].name + "\n";
    }
    if (!replaceFile(base + "/studio.txt", s)) g_log.line("could not save settings");
}

void App::loadSettings() {
    FILE* f = fopen((base + "/studio.txt").c_str(), "r");
    if (!f) f = fopen((base + "/settings.txt").c_str(), "r");       // first start: take over Couch Recorder's
    if (!f) return;
    char line[400];
    int version = 0;
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char* eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        std::string k = line, text = eq + 1;
        float v = 0;
        bool num = sscanf(eq + 1, "%f", &v) == 1 && isfinite(v);
        if (k.size() > 3 && k[0] == 's' && k[1] >= '0' && k[1] < '0' + VOICE_COUNT && k[2] == '.') {
            Sound& s = sounds[k[1] - '0'];
            if (k.substr(3) == "cab") { for (size_t i = 0; i < cabs.size(); i++) if (cabs[i].name == text) s.cab = (int)i; }
            else for (int p = 0; num && p < P_COUNT; p++) if (k.substr(3) == kParams[p].name) s.p.value[p] = clampTo(v, kParams[p].min, kParams[p].max);
            continue;
        }
        if (!num) continue;
        int i = (int)clampTo(v, -10000.0f, 10000.0f);
        if (k == "sound") sound = clampTo(i, 0, VOICE_COUNT - 1);
        if (k == "version") version = i;
        if (k == "zoom") zoom = clampTo(i, 0, 3);
        if (k == "input") input = clampTo(i, 0, INPUT_COUNT - 1);
        if (k == "guitarSound") guitarSound = clampTo(i, 0, kGuitarVoices - 1);
        if (k == "bpm") bpm = clampTo(i, 40, 240);
        if (k == "beats") beats = clampTo(i, 2, 8);
        if (k == "countBars") countBars = clampTo(i, 1, 4);
        if (k == "click") click = (Session::Click)clampTo(i, 0, 2);
        if (k == "clickDb") clickDb = clampTo(i, -30, 6);
        if (k == "safety") safety = clampTo(i, 0, 8);
        if (k == "block") block = clampTo(i, 0, 2);
        if (k == "usb") usb = clampTo(i, 0, 3);
        if (k == "mode") g_mon.mode = (Monitor::Mode)clampTo(i, 0, 2);
        if (k == "listenMs") listen[0] = clampTo(v, 0.0f, 400.0f);
        if (k == "listenMicMs") listen[1] = clampTo(v, 0.0f, 400.0f);
        if (k == "hearGuitar") hear[0] = i != 0;
        if (k == "hearMic") hear[1] = i != 0;
    }
    fclose(f);
    if (version < 4) {                      // the microphone and its delay changed, and testing left the buffers long
        sounds[VOICE_VOCAL] = {kPresets[VOICE_VOCAL], kPresets[VOICE_VOCAL].cab};
        hear[INPUT_MIC] = true;
        listen[INPUT_MIC] = 0;
        safety = 1; block = 0; usb = 0;
        g_mon.mode = Monitor::FASTEST;
        settingsAt = 1;
    }
}

void App::pickCab(int i) {
    sounds[sound].cab = i;
    std::string error;
    if (cabs[i].path.empty()) makeCab(i, &ir);
    else if (!loadCab(cabs[i].path.c_str(), &ir, &error)) { ir = CabIr(); say("Cab " + cabs[i].name + ": " + error, true); }
    cabWaiting = true;                      // handed over in tick(), once the audio thread is ready
}

void App::pickSound(int i) {
    sound = i;
    amp.load(sounds[i].p);
    pickCab(sounds[i].cab);
}

// Also swaps the sound: the vocal one for the microphone, your last guitar sound for the cable.
void App::pickInput(int i) {
    if (i == input) return;
    if (input == INPUT_GUITAR && sound < kGuitarVoices) guitarSound = sound;
    input = i;
    g_cap.input = i;
    session.hearLive = hear[i];
    g_cap.request(Capture::IDLE);
    usbAt = now + 500000;
    zeroAt = now + 2500000;
    pickSound(i == INPUT_MIC ? (int)VOICE_VOCAL : guitarSound);
    say(i == INPUT_MIC ? listen[INPUT_MIC] > 0 ? "Microphone. Use headphones: near a speaker it can squeal." : "Microphone. If vocals land late: Setup, Measure it." : "Guitar cable");
}

// ---------- takes ----------

int App::latency() const { return std::max(0, (int)lrintf((g_mon.latencyMs() - g_mon.effectMs + listen[input]) * 48)); }

void App::applyMix() {
    for (int k = 0; k < kTracks; k++) {
        const Track* t = cur >= 0 ? &takes[cur].track[k] : nullptr;
        session.trackGain[k] = !t || t->mute ? 0 : powf(10, t->db / 20);
    }
}

void App::choose(int i) {
    if (mixAt && cur >= 0) saveTake(takes[cur]);
    mixAt = 0;
    if (cur != i) playhead = 0;
    cur = i;
    if (cur >= 0) { bpm = takes[cur].bpm; beats = takes[cur].beats; }
    applyMix();
}

void App::record() {
    if (portRc <= 0 || !g_cap.good() || !g_mon.flowing) return say(std::string(kInputs[input].name) + " is not running. Is it plugged in?", true);
    if (cur >= 0 && takes[cur].freeSlot() < 0) return say("This take has 4 tracks. Press OPTIONS for a new take.", true);
    newFolder = cur < 0;
    if (newFolder) {
        Take t;
        t.name = newTakeName(takes);
        t.dir = base + "/takes/" + t.name;
        t.bpm = bpm;
        t.beats = beats;
        if (mkdir(t.dir.c_str(), 0777)) return say("Cannot create " + t.dir, true);
        takes.push_back(t);
        cur = (int)takes.size() - 1;
        playhead = 0;
    }
    applyMix();
    slot = takes[cur].freeSlot();
    Session::Job j;
    j.kind = Session::RECORD;
    j.take = takes[cur];
    j.slot = slot;
    j.start = playhead;
    j.peaks = live = std::make_shared<Peaks>((size_t)(Session::kMaxFrames / Peaks::kStep + 1));
    waves.pause = true;
    j.latency = latency();
    j.bpm = bpm;
    j.beats = beats;
    j.countBars = countBars;
    j.click = click;
    if (!session.begin(j)) { waves.pause = false; return say("Still busy, try again", true); }
    say("Recording " + takes[cur].name + ", track " + std::to_string(slot + 1) + (playhead ? " from " + clockText(playhead, false) : ""));
    g_log.line("  latency %d samples (%.1f ms app, %.1f ms listening), %d bpm, %d beats, click %s", j.latency,
               g_mon.latencyMs() - g_mon.effectMs, listen[input], bpm, beats, kClicks[click]);
}

void App::play() {
    if (cur < 0 && !takes.empty()) choose((int)takes.size() - 1);
    if (cur < 0) return say("Nothing recorded yet");
    if (portRc <= 0) return say("The audio output is not running", true);
    Session::Job j;
    if (playhead >= takes[cur].frames()) playhead = 0;
    j.kind = Session::PLAY;
    j.take = takes[cur];
    j.start = playhead;
    j.bpm = bpm;
    j.beats = beats;
    j.click = click == Session::CLICK_ON ? Session::CLICK_ON : Session::CLICK_OFF;
    if (session.begin(j)) say("Playing " + takes[cur].name);
}

// Moves the playhead. While playing, playback carries on from the new place.
void App::skip(int64_t d, bool toStart) {
    if (cur < 0) return;
    const bool playing = !session.idle() && session.kind() == Session::PLAY;
    if (!session.idle() && !playing) return say("Stop first");
    int64_t from = playing && !replay ? session.position() : playhead;
    playhead = toStart ? 0 : clampTo<int64_t>(from + d, 0, takes[cur].frames());
    if (playing) { replay = true; session.stop(); }
}

void App::view() {
    const Session::Kind kind = session.kind();
    const bool running = !session.idle() && !replay && (kind == Session::PLAY || kind == Session::RECORD) && session.state() == Session::RUNNING;
    const bool rec = !session.idle() && kind == Session::RECORD;
    int64_t at = running ? session.position() : playhead, len = cur >= 0 ? takes[cur].frames() : 0;
    ui.playhead = std::max<int64_t>(0, at);
    if (rec) len = std::max(len, ui.playhead + 48000);
    const int64_t step = 10 * 48000;
    int64_t span = kZoom[zoom] ? kZoom[zoom] * 48000ll : std::max(step, rec ? (len + step - 1) / step * step : len);
    ui.viewFrom = kZoom[zoom] ? clampTo<int64_t>(ui.playhead - span / 2, 0, std::max<int64_t>(0, len - span)) : 0;
    ui.viewTo = ui.viewFrom + span;
    for (int k = 0; k < kTracks; k++) {
        Ui::Lane& l = ui.lane[k];
        l = Ui::Lane();
        l.name = "Track " + std::to_string(k + 1);
        l.value = "empty";
        if (rec && k == slot) {
            l.recording = true;
            l.value = "recording";
            l.peaks = live;
            l.frames = ui.playhead;
        } else if (cur >= 0 && takes[cur].track[k].used) {
            const Track& t = takes[cur].track[k];
            l.used = true;
            l.mute = t.mute;
            l.name = std::to_string(k + 1) + "  " + t.sound;
            l.value = t.mute ? "MUTED" : dbText(t.db);
            l.frames = t.frames;
            l.peaks = waves.get(takes[cur], k);
        }
    }
    ui.inputName = std::string(kInputs[input].name) + (g_cap.good() ? "" : " (not running)");
    ui.zoomName = kZoomNames[zoom];
}

void App::finishJob() {
    std::string text;
    bool ok;
    if (!session.takeResult(&text, &ok)) return;
    waves.pause = false;
    if (session.kind() == Session::RECORD) {
        Take& t = takes[cur];
        if (session.recordedFrames() > 0) {
            Track& k = t.track[slot];
            k = Track();
            k.used = true;
            k.frames = session.recordedFrames();
            k.sound = sounds[sound].p.name;
            waves.put(t, slot, live);
            bool saved = saveTake(t);
            applyMix();
            std::string done = "Saved " + t.name + ", track " + std::to_string(slot + 1) + " (" + clockText(k.frames, false) + ")";
            say(ok && saved ? done : done + ". " + (ok ? "Its settings could not be saved." : text), !ok || !saved);
        } else {
            if (newFolder) { rmdir(t.dir.c_str()); takes.pop_back(); cur = -1; }
            say(text, text != "Nothing recorded");
        }
        playhead = std::min(session.startedAt(), cur >= 0 ? takes[cur].frames() : 0);   // back to where it began, ready to listen
        live = nullptr;
    } else if (session.kind() == Session::PLAY) {
        if (replay) {
            replay = false;
            if (playhead < takes[cur].frames()) play();
        } else playhead = session.position() >= takes[cur].frames() ? 0 : session.position();
        if (!text.empty()) say(text, !ok); else if (session.idle()) say("");
    } else if (session.kind() == Session::CALIBRATE) {
        if (ok) {
            float v = session.measuredLatency() / 48.0f - (g_mon.latencyMs() - g_mon.effectMs);
            listen[input] = clampTo(roundf(v), 0.0f, 400.0f);
            settingsAt = now + 1000000;
            text += ". Listening delay set to " + std::to_string((int)listen[input]) + " ms.";
        }
        say(text, !ok);
    } else if (!text.empty()) say(text, !ok);
    else say("");
}

// ---------- controls ----------

void App::change(int row, int d, bool repeat) {
    const bool busy = !session.idle();
    auto step = [&](int& v, int lo, int hi, int by = 1) { int was = v; v = clampTo(v + d * by, lo, hi); return v != was; };
    settingsAt = now + 1500000;
    if (ui.page == PAGE_TRACKS) {
        if (row < kTracks) {
            if (cur < 0 || !takes[cur].track[row].used) return;
            float& v = takes[cur].track[row].db;
            v = clampTo(v + d, -40.0f, 6.0f);
            applyMix();
            mixAt = now + 1500000;
            return;
        }
        if (repeat) return;
        if (row == ROW_ZOOM) { step(zoom, 0, 3); return; }
        if (busy) return say("Stop first");
        pickInput(clampTo(input + d, 0, INPUT_COUNT - 1));
    } else if (ui.page == PAGE_SONG) {
        if (row == SONG_HEAR) { if (!repeat) session.hearLive = hear[input] = d > 0; return; }
        if (row == SONG_CLICKDB) { step(clickDb, -30, 6, 2); session.clickGain = powf(10, clickDb / 20.0f); return; }
        if (busy) return say("Stop first");
        if (row == SONG_TEMPO || row == SONG_BEATS) {         // a click at another tempo would not fit what is recorded
            if (cur >= 0 && takes[cur].used()) { if (!repeat) say("Tempo is fixed once a take has a track. OPTIONS starts a new take."); return; }
            if (row == SONG_TEMPO) step(bpm, 40, 240); else step(beats, 2, 8);
        }
        if (row == SONG_CLICK) { int c = click; if (step(c, 0, 2)) click = (Session::Click)c; }
        if (row == SONG_COUNT) step(countBars, 1, 4);
    } else if (ui.page == PAGE_AMP || ui.page == PAGE_EFFECTS) {
        const bool fx = ui.page == PAGE_EFFECTS;
        const int n = fx ? 6 : 7;
        if (row == 0) { if (!repeat) pickSound((sound + d + VOICE_COUNT) % VOICE_COUNT); return; }
        if (row <= n) {
            int p = fx ? kFxRows[row - 1] : kAmpRows[row - 1];
            float& v = sounds[sound].p.value[p];
            v = clampTo(v + d * kParams[p].step, kParams[p].min, kParams[p].max);
            amp.set(p, v);
        } else if (!fx && !repeat) pickCab((sounds[sound].cab + d + (int)cabs.size()) % (int)cabs.size());
    } else if (ui.page == PAGE_SETUP) {
        if (row == 0) { listen[input] = clampTo(listen[input] + d, 0.0f, 400.0f); return; }
        if (row == 1 || repeat) return;
        if (busy) return say("Stop first");
        if (row == 2 && step(safety, 0, 8)) g_mon.safety = kSafety[safety];
        if (row == 3 && step(block, 0, 2)) openPort();
        if (row == 4 && input == INPUT_MIC) return say("The microphone does not use this setting");
        if (row == 4 && step(usb, 0, 3)) {
            g_mon.inputBlock = kUsb[usb] * 48;
            g_cap.usbMs = kUsb[usb];
            g_cap.request(Capture::IDLE);
            usbAt = now + 500000;
        }
        if (row == 5) { int m = g_mon.mode; if (step(m, 0, 2)) { g_mon.stop(); g_mon.mode = (Monitor::Mode)m; openPort(); } }
        zeroAt = now + 1500000;
    }
}

void App::tick(uint32_t p, uint32_t held, int64_t t) {
    now = t;
    ui.frame++;
    finishJob();
    const bool idle = session.idle();
    int count = ui.page == PAGE_TRACKS ? (int)TRACK_ROWS : (int)ui.rows.size();

    if (ask != ASK_NONE) {                  // a question takes every button
        if (p & B_CROSS) {
            std::string error;
            Ask what = ask;
            ask = ASK_NONE;
            if (cur < 0 || !idle) say("Nothing deleted");
            else if (what == ASK_TAKE) {
                std::string name = takes[cur].name;
                bool ok = deleteTake(takes[cur], &error);
                mixAt = 0;
                takes = scanTakes(base);
                cur = -1;
                playhead = 0;
                say(ok ? "Deleted " + name : name + ": " + error, !ok);
            } else {
                Take& k = takes[cur];
                bool ok = deleteTrack(k, slot, &error);
                if (ok) ok = saveTake(k);
                applyMix();
                say(ok ? "Deleted track " + std::to_string(slot + 1) + " of " + k.name : "Track " + std::to_string(slot + 1) + ": " + error, !ok);
            }
        } else if (p & (B_CIRCLE | B_TRIANGLE | B_SQUARE | B_OPTIONS)) { ask = ASK_NONE; say("Nothing deleted"); }
        p = held = 0;
    }

    if (p & (B_L1 | B_R1)) {
        rowOf[ui.page] = ui.row;
        ui.page = (ui.page + (p & B_R1 ? 1 : PAGE_COUNT - 1)) % PAGE_COUNT;
        ui.row = rowOf[ui.page];
        if (ui.page == PAGE_TAKES) ui.row = cur >= 0 ? (int)takes.size() - 1 - cur : 0;
        ui.first = 0;
        buildRows();
        count = ui.page == PAGE_TRACKS ? (int)TRACK_ROWS : (int)ui.rows.size();
    }
    int move = p & B_DOWN ? 1 : p & B_UP ? -1 : 0, d = p & B_RIGHT ? 1 : p & B_LEFT ? -1 : 0;
    bool repeat = false;
    const uint32_t steer = B_UP | B_DOWN | B_LEFT | B_RIGHT | B_L2 | B_R2;
    int jump = p & B_R2 ? 1 : p & B_L2 ? -1 : 0;
    if (!(held & steer) || (p & steer)) heldSince = now;
    else if (now - heldSince > 400000) {    // holding repeats
        heldSince += held & (B_L2 | B_R2) ? 250000 : 70000;
        jump = held & B_R2 ? 1 : held & B_L2 ? -1 : 0;
        repeat = true;
        move = held & B_DOWN ? 1 : held & B_UP ? -1 : 0;
        d = held & B_RIGHT ? 1 : held & B_LEFT ? -1 : 0;
    }
    if (move && count) {
        int to = repeat ? clampTo(ui.row + move, 0, count - 1) : (ui.row + move + count) % count;
        if (ui.page != PAGE_TAKES) ui.row = to;
        else if (idle && !takes.empty()) { ui.row = to; choose((int)takes.size() - 1 - to); }
    } else if (d) change(ui.row, d, repeat);
    if (jump) skip(jump * (int64_t)kSkip, false);
    if (p & B_L3) skip(0, true);

    if (p & B_SQUARE) { if (idle) record(); else { replay = false; session.stop(); } }
    else if (p & B_CROSS) {
        if (!idle) { replay = false; session.stop(); }
        else if (ui.page == PAGE_SETUP && ui.row == 1) {
            Session::Job j;
            j.kind = Session::CALIBRATE;
            if (portRc <= 0 || !g_cap.good()) say(std::string(kInputs[input].name) + " is not running. Is it plugged in?", true);
            else if (session.begin(j)) say("Listening for 8 beeps. Keep it still and don't play.");
        } else play();
    } else if ((p & B_OPTIONS) && idle) {
        choose(-1);
        ui.page = PAGE_TRACKS;
        ui.row = 0;
        say("New take. Press SQUARE to record.");
    } else if (p & B_TRIANGLE) {
        if (takeRow() && cur >= 0 && takes[cur].track[ui.row].used) {
            takes[cur].track[ui.row].mute ^= true;
            applyMix();
            mixAt = now + 500000;
        } else if (ui.page == PAGE_AMP || ui.page == PAGE_EFFECTS) amp.bypass = !amp.bypass;
        else if (ui.page == PAGE_TAKES && cur >= 0) { if (idle) ask = ASK_TAKE; else say("Stop first"); }
    } else if (p & B_CIRCLE) {
        if (takeRow() && cur >= 0 && takes[cur].track[ui.row].used) {
            if (idle) { ask = ASK_TRACK; slot = ui.row; } else say("Stop first");
        } else if (ui.page == PAGE_AMP || ui.page == PAGE_EFFECTS) {
            sounds[sound] = {kPresets[sound], kPresets[sound].cab};
            pickSound(sound);
            settingsAt = now + 1000000;
            say(std::string(kPresets[sound].name) + " is back to its original settings");
        } else if (ui.page == PAGE_TAKES && cur >= 0) {
            Session::Job j;
            j.kind = Session::EXPORT;
            j.take = takes[cur];
            j.exportBase = base;
            if (session.begin(j)) say("Exporting " + takes[cur].name); else say("Stop first");
        } else if (ui.page == PAGE_SETUP) zeroAt = 1;
    }
    if (p & B_R3) {
        if (idle) pickInput(input == INPUT_MIC ? INPUT_GUITAR : INPUT_MIC); else say("Stop first");
    }
    if (p & B_TOUCH) g_mon.muted = !g_mon.muted;

    // Block size of whatever is running: the microphone's comes from the PS4, the cable's from Setup.
    {
        int want = input == INPUT_MIC ? g_cap.blockFrames.load() : kUsb[usb] * 48;
        if (want && g_mon.inputBlock != want) g_mon.inputBlock = want;
    }
    // The chosen input is unplugged and the other one is there: use that.
    {
        const int other = input == INPUT_MIC ? INPUT_GUITAR : INPUT_MIC;
        if (g_cap.good() || usbAt || !session.idle() || g_cap.present[input] != 0 || g_cap.present[other] != 1) missingAt = 0;
        else if (!missingAt) missingAt = now;
        else if (now - missingAt > 1000000) {
            missingAt = 0;
            pickInput(other);
            say(std::string("Switched to the ") + (other == INPUT_MIC ? "microphone" : "guitar cable") + ", the only one plugged in");
        }
    }
    if (cabWaiting && amp.setCab(ir)) cabWaiting = false;
    if (usbAt && now > usbAt && !g_cap.good()) { usbAt = 0; g_cap.request(route()); }
    if (session.idle()) {                   // small files, written only when nothing else needs the disk
        if (settingsAt && now > settingsAt) { settingsAt = 0; saveSettings(); }
        if (mixAt && now > mixAt) { mixAt = 0; if (cur >= 0 && !saveTake(takes[cur])) say("Could not save the track volumes", true); }
    }
    if (zeroAt && now > zeroAt) { zeroAt = 0; g_mon.resetCounters(); session.diskLate = 0; lostBase = g_cap.usbLate + g_cap.usbPacketErrors; }
    buildRows();
    view();
    logStatus(now);
}

void App::buildRows() {
    char b[200];
    ui.rows.clear();
    const Take* t = cur >= 0 ? &takes[cur] : nullptr;
    auto param = [&](int p) {
        const ParamInfo& k = kParams[p];
        float v = sounds[sound].p.value[p];
        if (p == P_GATE && v <= k.min) snprintf(b, sizeof b, "Off");
        else if (p == P_GATE || p == P_DELAYMS) snprintf(b, sizeof b, "%.0f %s", v, k.unit);
        else if (p == P_TREMHZ) snprintf(b, sizeof b, "%.1f Hz", v);
        else if (*k.unit) snprintf(b, sizeof b, "%+.0f %s", v, k.unit);
        else snprintf(b, sizeof b, "%.1f", v);
        std::string note = p == P_GATE ? (amp.gateGain > 0.5f ? "open" : "shut") : p == P_LEVEL && amp.reduction < 0.94f ? "limiting" : "";
        const char* name = p == P_DRIVE && sounds[sound].p.voice == VOICE_VOCAL ? "Compressor" : k.name;
        ui.rows.push_back({name, b, note, (v - k.min) / (k.max - k.min), (bool)amp.bypass});
    };
    const char* off = amp.bypass ? "AMP IS OFF" : "";
    switch (ui.page) {
    case PAGE_SONG:
        ui.rows.push_back({"Tempo", std::to_string(bpm) + " BPM", t && t->used() ? "fixed for this take" : "", -1, t && t->used()});
        ui.rows.push_back({"Metronome", kClicks[click], "", -1, false});
        ui.rows.push_back({"Count-in", std::to_string(countBars) + (countBars == 1 ? " bar" : " bars"), click == Session::CLICK_OFF ? "metronome is off" : "", -1, click == Session::CLICK_OFF});
        ui.rows.push_back({"Beats per bar", std::to_string(beats), "", -1, t && t->used()});
        ui.rows.push_back({"Metronome volume", dbText(clickDb), "", (clickDb + 30) / 36.0f, false});
        ui.rows.push_back({"Hear yourself", session.hearLive ? "On" : "Off", "off: still recorded", -1, false});
        break;
    case PAGE_AMP:
        ui.rows.push_back({"Sound", sounds[sound].p.name, off, -1, false});
        for (int p : kAmpRows) param(p);
        ui.rows.push_back({"Cab", cabs[sounds[sound].cab].name, "", -1, (bool)amp.bypass});
        break;
    case PAGE_EFFECTS:
        ui.rows.push_back({"Sound", sounds[sound].p.name, off, -1, false});
        for (int p : kFxRows) param(p);
        break;
    case PAGE_TAKES:
        for (int i = (int)takes.size() - 1; i >= 0; i--) {
            int n = takes[i].used();
            ui.rows.push_back({takes[i].name, clockText(takes[i].frames(), false), std::to_string(n) + (n == 1 ? " track" : " tracks"), -1, i != cur});
        }
        break;
    case PAGE_SETUP:
        snprintf(b, sizeof b, "%.0f ms", listen[input]);
        ui.rows.push_back({"Listening delay", b, input == INPUT_MIC ? "for the microphone" : "for the guitar", -1, false});
        ui.rows.push_back({"Measure it", "press X", input == INPUT_MIC ? "headphone against the microphone" : "headphone against the pickups", -1, false});
        snprintf(b, sizeof b, "%.1f ms", kSafety[safety] / 48.0);
        ui.rows.push_back({"Safety buffer", b, "raise if Underruns climbs", -1, false});
        snprintf(b, sizeof b, "%.1f ms", kBlocks[block] / 48.0);
        ui.rows.push_back({"Output block", b, "raise if Late climbs", -1, false});
        ui.rows.push_back({"USB block", std::to_string(kUsb[usb]) + " ms", "raise if Gaps climbs", -1, false});
        ui.rows.push_back({"Output mode", kModes[g_mon.mode], "Fast or Safe if it crackles", -1, false});
        break;
    }
    const int n = ui.page == PAGE_TRACKS ? (int)TRACK_ROWS : (int)ui.rows.size();
    ui.row = clampTo(ui.row, 0, std::max(0, n - 1));
    ui.first = clampTo(ui.first, ui.row - kVisibleRows + 1, ui.row);
    ui.first = clampTo(ui.first, 0, std::max(0, n - kVisibleRows));

    // Header
    const Session::Phase ph = session.state();
    const Session::Kind kind = session.kind();
    const int64_t pos = session.position();
    ui.input = input == INPUT_MIC ? "Mic" : "Guitar";
    ui.take = t ? t->name : "New take";
    ui.light = ph == Session::IDLE ? 0 : kind == Session::EXPORT || kind == Session::CALIBRATE || ph != Session::RUNNING || pos < session.startedAt() ? 3 : kind == Session::RECORD ? 1 : 2;
    if (ph == Session::IDLE) ui.timer = clockText(playhead, true);
    else if (kind == Session::EXPORT) ui.timer = std::to_string(session.progress.load()) + "%";
    else if (kind == Session::CALIBRATE) ui.timer = "beeps";
    else if (replay) ui.timer = clockText(playhead, true);
    else if (ph != Session::RUNNING) ui.timer = "...";
    else if (pos < session.startedAt()) ui.timer = "in " + std::to_string((int)ceil((session.startedAt() - pos) * (double)bpm / (48000 * 60)));
    else ui.timer = clockText(pos, true);

    // Help
    const bool idle = ph == Session::IDLE;
    int free = t ? t->freeSlot() : 0;
    std::string sq = !idle ? "SQUARE: stop" : free < 0 ? "OPTIONS: new take" : "SQUARE: record " + (t ? "track " + std::to_string(free + 1) + (playhead ? " from " + clockText(playhead, false) : "") : std::string("a new take"));
    ui.help[0] = sq + (idle ? "    X: play" : "    X: stop") + (idle && t && free >= 0 ? "    OPTIONS: new take" : "") + (idle || kind == Session::PLAY ? "    L2/R2: skip 5 s" : "");
    static const char* page[] = {"LEFT/RIGHT: volume    TRIANGLE: mute track    CIRCLE: delete track", "D-pad: choose and change",
                                 "TRIANGLE: amp on/off    CIRCLE: reset this sound",
                                 "TRIANGLE: amp on/off    CIRCLE: reset this sound", "CIRCLE: export    TRIANGLE: delete take", "CIRCLE: zero the counters"};
    ui.help[1] = page[ui.page];
    if (ui.page == PAGE_TRACKS && !(takeRow() && t && t->track[ui.row].used)) ui.help[1] = "D-pad: choose and change    L3: start    R3: guitar/mic    TOUCHPAD: mute all";
    if (ui.page == PAGE_TAKES && takes.empty()) ui.help[1] = "No takes yet";
    if (idle && ui.page == PAGE_SETUP && ui.row == 1) ui.help[0] = "X: start the beeps (turn the headphones up)";
    ui.ask[0] = ui.ask[1] = "";
    if (ask != ASK_NONE && t) {
        ui.ask[0] = ask == ASK_TAKE ? "Delete " + t->name + " and its " + std::to_string(t->used()) + (t->used() == 1 ? " track?" : " tracks?")
                                    : "Delete track " + std::to_string(slot + 1) + " of " + t->name + "?";
        ui.ask[1] = "X: delete for good        CIRCLE: keep";
    }

    // Bottom line
    ui.statusOk = false;
    if (portRc <= 0) { snprintf(b, sizeof b, "AUDIO OUTPUT FAILED: 0x%08X", (unsigned)portRc); ui.status = b; }
    else if (g_mon.outErrors) { snprintf(b, sizeof b, "Output error 0x%08X", (unsigned)g_mon.lastError.load()); ui.status = b; }
    else if (!g_cap.good()) ui.status = g_cap.status();
    else if (Capture::nowUs() - g_cap.lastBlockUs > 3000000) ui.status = "No sound data. Replug the cable.";
    else if (g_cap.measuredRate() && g_cap.measuredRate() < 46500) {
        snprintf(b, sizeof b, "%s: only %d%% of the sound is arriving", kInputs[input].name, g_cap.measuredRate() / 480);
        ui.status = b;
    }
    else if (g_mon.muted) ui.status = "MUTED: press the touchpad";
    else { ui.statusOk = true; snprintf(b, sizeof b, "Live. Delay inside the PS4 about %.0f ms", g_mon.latencyMs()); ui.status = b; }
    unsigned lost = g_cap.usbLate + g_cap.usbPacketErrors - lostBase, u = g_mon.underruns, l = g_mon.lateBlocks, k = session.diskLate;
    snprintf(b, sizeof b, "Underruns %u  Late %u  Gaps %u  Disk %u", zeroAt ? 0 : u, zeroAt ? 0 : l, zeroAt ? 0 : lost, k);
    ui.counters = b;
    ui.countersBad = !zeroAt && u + l + lost + k;
}

void App::logStatus(int64_t t) {
    int a = g_cap.peak.exchange(0), b = g_mon.outPeak.exchange(0);
    inPeak = std::max(inPeak, a);
    outPeak = std::max(outPeak, b);
    ui.inDb = std::max(toDb(a), std::max(-96.0f, ui.inDb - 1.2f));
    ui.outDb = std::max(toDb(b), std::max(-96.0f, ui.outDb - 1.2f));
    if (t - logAt < 10000000) return;
    logAt = t;
    int low = g_mon.lowest.exchange(1 << 30);
    g_log.line("est %.1f ms, underruns %u, late %u, input late %u, packet errors %u, skips %u, out errors %u | in %d Hz out %d Hz, lowest %d, "
               "drift %d ppm, render max %d us, disk late %u | in %.0f out %.0f dBFS", g_mon.latencyMs(), g_mon.underruns.load(), g_mon.lateBlocks.load(),
               g_cap.usbLate.load(), g_cap.usbPacketErrors.load(), g_mon.skips.load(), g_mon.outErrors.load(), g_cap.measuredRate(), g_mon.outRate(),
               low == 1 << 30 ? -1 : low, g_mon.driftPpm.load(), g_mon.workUs.exchange(0), session.diskLate.load(), toDb(inPeak), toDb(outPeak));
    inPeak = outPeak = 0;
}
}  // namespace studio
