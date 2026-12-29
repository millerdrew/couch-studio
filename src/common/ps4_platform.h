// Screen and controller for PS4. Signatures come from the installed OpenOrbis headers;
// the call sequence follows its samples/_common/graphics.cpp and samples/input.
#pragma once
#include <orbis/libkernel.h>
#include <orbis/Pad.h>
#include "canvas.h"

struct Screen {
    int32_t init();                 // 0 on success, otherwise the failing call's code
    const char* failedCall = "";
    int32_t present(const Canvas&); // waits for vsync; returns SubmitFlip's code
private:
    int32_t video = -1;
    OrbisKernelEqueue queue{};
    void* buf[2] = {};
    int back = 0;
    int64_t frame = 0;
};

struct Pad {
    int32_t init();                 // handle (>= 0) or error code
    uint32_t poll();                // buttons newly pressed since the last call
    uint32_t buttons() const { return held; }  // buttons down now
    int32_t handle = -1, readRc = 0;
    bool connected = false;
private:
    uint32_t held = 0;
};
