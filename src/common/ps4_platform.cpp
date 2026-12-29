#include "ps4_platform.h"
#include <orbis/UserService.h>
#include <orbis/VideoOut.h>
#include <string.h>

static const size_t kAlign = 0x200000;  // 2 MiB, as used by the OpenOrbis sample
static const size_t kFrame = (Canvas::W * Canvas::H * 4 + kAlign - 1) / kAlign * kAlign;

int32_t Screen::init() {
    int32_t rc;
#define TRY(name, expr) if ((rc = (expr)) < 0) { failedCall = name; return rc; }
    TRY("sceVideoOutOpen", video = sceVideoOutOpen(ORBIS_VIDEO_USER_MAIN, ORBIS_VIDEO_OUT_BUS_MAIN, 0, nullptr));
    TRY("sceKernelCreateEqueue", sceKernelCreateEqueue(&queue, "couch flip"));
    TRY("sceVideoOutAddFlipEvent", sceVideoOutAddFlipEvent(queue, video, nullptr));
    off_t off = 0;
    void* mem = nullptr;
    // Memory type 3 and protection 0x33 are undocumented; values from the OpenOrbis sample.
    TRY("sceKernelAllocateDirectMemory",
        sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), kFrame * 2, kAlign, 3, &off));
    TRY("sceKernelMapDirectMemory", sceKernelMapDirectMemory(&mem, kFrame * 2, 0x33, 0, off, kAlign));
    buf[0] = mem;
    buf[1] = (char*)mem + kFrame;
    memset(mem, 0, kFrame * 2);
    OrbisVideoOutBufferAttribute attr;
    memset(&attr, 0, sizeof attr);
    // 0x80000000 = 8-bit BGRA sRGB, value from the OpenOrbis sample.
    sceVideoOutSetBufferAttribute(&attr, 0x80000000, ORBIS_VIDEO_OUT_TILING_MODE_LINEAR,
                                  ORBIS_VIDEO_OUT_ASPECT_RATIO_16_9, Canvas::W, Canvas::H, Canvas::W);
    TRY("sceVideoOutRegisterBuffers", sceVideoOutRegisterBuffers(video, 0, buf, 2, &attr));
    TRY("sceVideoOutSetFlipRate", sceVideoOutSetFlipRate(video, ORBIS_VIDEO_OUT_FLIP_60HZ));
#undef TRY
    return 0;
}

int32_t Screen::present(const Canvas& c) {
    memcpy(buf[back], c.px.data(), c.px.size() * 4);
    int32_t rc = sceVideoOutSubmitFlip(video, back, ORBIS_VIDEO_OUT_FLIP_VSYNC, ++frame);
    if (rc < 0) { sceKernelUsleep(16000); return rc; }
    for (int tries = 0; tries < 10; tries++) {  // bounded, so a lost event can't hang the app
        OrbisVideoOutFlipStatus st;
        memset(&st, 0, sizeof st);
        sceVideoOutGetFlipStatus(video, &st);
        if (st.flipArg >= frame) break;
        OrbisKernelEvent ev;
        int32_t n = 0;
        OrbisKernelUseconds timeout = 50000;
        sceKernelWaitEqueue(queue, &ev, 1, &n, &timeout);
    }
    back ^= 1;
    return rc;
}

int32_t Pad::init() {
    OrbisUserServiceInitializeParams p;
    memset(&p, 0, sizeof p);
    p.priority = ORBIS_KERNEL_PRIO_FIFO_LOWEST;
    sceUserServiceInitialize(&p);
    int32_t user = -1, rc = sceUserServiceGetInitialUser(&user);
    if (rc < 0) return handle = rc;
    if ((rc = scePadInit()) < 0) return handle = rc;
    return handle = scePadOpen(user, ORBIS_PAD_PORT_TYPE_STANDARD, 0, nullptr);
}

uint32_t Pad::poll() {
    if (handle < 0) return 0;
    OrbisPadData d;
    memset(&d, 0, sizeof d);
    readRc = scePadReadState(handle, &d);
    connected = readRc >= 0 && d.connected;
    uint32_t now = connected ? d.buttons : 0, pressed = now & ~held;
    held = now;
    return pressed;
}
