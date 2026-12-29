#include "ps4_inputs.h"
#include <orbis/libkernel.h>
#include <orbis/Sysmodule.h>
#include <string>
#include "capture.h"
#include "log.h"

static int32_t loadLib(const char* file) {  // same order as the Phase 0 check that worked
    static const char* dirs[] = {"/system/common/lib/", "/system/priv/lib/", ""};
    int32_t h = -1;
    for (const char* d : dirs) {
        std::string p = std::string(d) + file;
        h = (int32_t)sceKernelLoadStartModule(p.c_str(), 0, nullptr, 0, nullptr, nullptr);
        g_log.line("load %s = 0x%08X", p.c_str(), (unsigned)h);
        if (h >= 0) break;
    }
    return h;
}

template <class F> static bool sym(int32_t lib, const char* name, F& fn) {
    void* p = nullptr;
    int32_t rc = sceKernelDlsym(lib, name, &p);
    fn = rc == 0 ? (F)p : nullptr;
    if (!fn) g_log.line("  missing %s 0x%08X", name, (unsigned)rc);
    return fn != nullptr;
}

void loadAudioInApi() {
    if (g_cap.ainOk) return;
    g_log.line("sysmodule AudioIn 0x%08X", (unsigned)sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_AUDIOIN));
    int32_t h = loadLib("libSceAudioIn.sprx");
    if (h >= 0) {
        AudioInApi& f = g_cap.ain;
        bool ok = sym(h, "sceAudioInOpen", f.open);
        ok &= sym(h, "sceAudioInInput", f.input);
        ok &= sym(h, "sceAudioInClose", f.close);
        sym(h, "sceAudioInHqOpen", f.hqOpen);
        sym(h, "sceAudioInGetSilentState", f.silentState);
        g_cap.ainOk = ok;
    }
}

void loadInputApis(bool audioIn) {
    if (audioIn) loadAudioInApi();
    g_log.line("sysmodule Usbd 0x%08X", (unsigned)sceSysmoduleLoadModule(ORBIS_SYSMODULE_USBD));
    int32_t h = loadLib("libSceUsbd.sprx");
    if (h >= 0) {
        UsbApi& f = g_cap.usb;
        bool ok = true;
#define S(field, name) ok &= sym(h, "sceUsbd" name, f.field)
        S(init, "Init"); S(getDeviceList, "GetDeviceList"); S(freeDeviceList, "FreeDeviceList");
        S(getDeviceDescriptor, "GetDeviceDescriptor"); S(openVidPid, "OpenDeviceWithVidPid"); S(close, "Close");
        S(claim, "ClaimInterface"); S(release, "ReleaseInterface"); S(driverActive, "KernelDriverActive");
        S(detachDriver, "DetachKernelDriver"); S(attachDriver, "AttachKernelDriver");
        S(setAlt, "SetInterfaceAltSetting"); S(control, "ControlTransfer"); S(allocTransfer, "AllocTransfer");
        S(freeTransfer, "FreeTransfer"); S(fillIso, "FillIsoTransfer"); S(setIsoLengths, "SetIsoPacketLengths");
        S(submit, "SubmitTransfer"); S(cancel, "CancelTransfer"); S(handleEvents, "HandleEventsTimeout");
#undef S
        g_cap.usbOk = ok;
    }
}
