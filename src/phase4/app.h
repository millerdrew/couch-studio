// The couch recorder's controls. Portable: tests/test_recorder.cpp presses the buttons on a PC.
#pragma once
#include <stdint.h>
#include <string>
#include <vector>
#include "../recorder/session.h"
#include "screen.h"

// Same values as OpenOrbis pad.h; main.cpp checks that at compile time.
enum Button : uint32_t { B_OPTIONS = 0x8, B_UP = 0x10, B_RIGHT = 0x20, B_DOWN = 0x40, B_LEFT = 0x80, B_L1 = 0x400, B_R1 = 0x800,
                         B_TRIANGLE = 0x1000, B_CIRCLE = 0x2000, B_CROSS = 0x4000, B_SQUARE = 0x8000, B_TOUCH = 0x100000 };

class App {
public:
    App(Amp& a, Session& s) : amp(a), session(s) {}
    void start(const std::string& base);    // loads settings and takes, opens the audio port, starts the cable
    void tick(uint32_t pressed, uint32_t held, int64_t nowUs);
    Ui ui;
    const std::vector<Take>& all() const { return takes; }
    int selected() const { return cur; }    // -1: the next recording starts a new take
    float listenMs() const { return listen; }
private:
    struct Cab { std::string name, path; };
    struct Sound { Preset p; int cab; };

    void pickInput(int i);
    void openPort();
    void pickCab(int i);
    void pickSound(int i);
    void applyMix();
    void saveSettings();
    void loadSettings();
    void say(const std::string& s, bool bad = false);
    void record();
    void play();
    void finishJob();
    void change(int row, int d, bool repeat);
    void choose(int take);
    void buildRows();
    void logStatus(int64_t now);
    int latency() const;
    bool takeRow() const { return ui.page == PAGE_RECORD && ui.row < kTracks; }

    Amp& amp;
    Session& session;
    std::string base;
    std::vector<Take> takes;
    std::vector<Cab> cabs;
    Sound sounds[VOICE_COUNT];
    int input = 0, guitarSound = 0, sound = 0, cur = -1, slot = 0, rowOf[PAGE_COUNT] = {};
    int bpm = 100, beats = 4, countBars = 1, clickDb = -6;
    Session::Click click = Session::CLICK_COUNT_IN;
    int safety = 1, block = 0, usb = 0;     // positions in the lists in app.cpp
    float listen = 0;                       // delay after the PS4: headphones, TV or soundbar
    CabIr ir;
    bool cabWaiting = false, newFolder = false;
    int portRc = 0;
    enum Ask { ASK_NONE, ASK_TAKE, ASK_TRACK } ask = ASK_NONE;
    int64_t now = 0, heldSince = 0, settingsAt = 0, mixAt = 0, usbAt = 0, zeroAt = 0, logAt = 0;
    uint32_t lostBase = 0;
    int inPeak = 0, outPeak = 0;
};
