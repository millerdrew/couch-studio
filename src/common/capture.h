// Input capture, routes A (sceAudioIn) and B (libSceUsbd). Portable: the PS4 libraries are
// passed in as function tables, so tests/test_capture.cpp can run it on a PC with fakes.
#pragma once
#include <stdint.h>
#include <atomic>
#include <mutex>
#include <string>
#include <thread>

// UNDOCUMENTED in OpenOrbis (names only). Signatures from shadPS4 audioin.h. Change here if wrong.
struct AudioInApi {
    int32_t (*open)(int32_t user, uint32_t type, uint32_t index, uint32_t len, uint32_t freq, uint32_t fmt);
    int32_t (*hqOpen)(int32_t user, uint32_t type, uint32_t index, uint32_t len, uint32_t freq, uint32_t fmt);
    int32_t (*input)(int32_t handle, void* dest);
    int32_t (*close)(int32_t handle);
    int32_t (*silentState)(int32_t handle);
};
enum { FMT_S16_MONO = 0, FMT_S16_STEREO = 2 };  // shadPS4 audioin.h

struct UsbTimeval { int64_t sec, usec; };       // struct timeval on 64-bit FreeBSD
typedef void (*UsbCallback)(void* transfer);
// Signatures from OpenOrbis Usbd.h, except: freeDeviceList's second argument, fillIso's packet
// count and handleEvents' timeval, which follow libusb and shadPS4.
struct UsbApi {
    int32_t (*init)();
    int32_t (*getDeviceList)(void*** list);
    int32_t (*freeDeviceList)(void** list, int32_t unref);
    int32_t (*getDeviceDescriptor)(void* dev, uint8_t* desc18);
    void* (*openVidPid)(uint16_t vid, uint16_t pid);
    void (*close)(void* h);
    int32_t (*claim)(void* h, int32_t iface);
    int32_t (*release)(void* h, int32_t iface);
    int32_t (*driverActive)(void* h, int32_t iface);
    int32_t (*detachDriver)(void* h, int32_t iface);
    int32_t (*attachDriver)(void* h, int32_t iface);
    int32_t (*setAlt)(void* h, int32_t iface, int32_t alt);
    int32_t (*control)(void* h, uint8_t type, uint8_t req, uint16_t value, uint16_t index, uint8_t* data,
                       uint16_t len, uint32_t timeoutMs);
    void* (*allocTransfer)(int32_t packets);
    void (*freeTransfer)(void* t);
    void (*fillIso)(void* t, void* h, uint8_t ep, uint8_t* buf, int32_t len, int32_t packets, UsbCallback cb,
                    void* user, uint32_t timeoutMs);
    void (*setIsoLengths)(void* t, uint32_t len);
    int32_t (*submit)(void* t);
    int32_t (*cancel)(void* t);
    int32_t (*handleEvents)(UsbTimeval* tv);
};

// Where the fields of libusb_transfer sit. FreeBSD 9 and current libusb differ, so this is
// measured from a transfer that the library itself filled in.
struct IsoLayout { int status, desc, stride; };
bool findIsoLayout(const uint8_t* t, UsbCallback cb, void* user, const uint8_t* buf, int packets, int packetLen, IsoLayout* out);

// Decides whether the sound really comes from the cable: it must stop on unplug and return on replug.
struct IdentityCheck {
    enum State { WAIT_SIGNAL, UNPLUG, CHECKING, REPLUG, VERIFIED, WRONG_SOURCE } state = WAIT_SIGNAL;
    void update(bool cablePresent, bool signal, double now);
    const char* text() const;
    void reset() { state = WAIT_SIGNAL; since = 0; }
private:
    double since = 0;
};

// USB inputs route B can use. Both send 16-bit mono at 48 kHz from interface 1, alternate 1, endpoint 0x82.
struct InputDevice { const char* name; uint16_t vid, pid; uint8_t featureUnit; int packetLen; };
enum { INPUT_GUITAR, INPUT_MIC, INPUT_COUNT };
extern const InputDevice kInputs[INPUT_COUNT];

class Capture {
public:
    enum Route { IDLE, SCAN_A, RUN_A, RUN_B, RUN_MIC };
    AudioInApi ain{};
    UsbApi usb{};
    bool ainOk = false, usbOk = false;
    int32_t userId = 0;

    void start();                      // begins the worker and USB watch threads
    void request(Route r) { want = r; }
    Route wanted() const { return want; }
    std::string status();              // one line for the screen
    bool good() const { return capturing; }

    std::atomic<int> cable{-1};        // the chosen input: -1 unknown, 0 absent, 1 present
    std::atomic<int> peak{0};          // highest sample since the screen last took it
    std::atomic<int64_t> lastSignalUs{0}, lastBlockUs{0};
    std::atomic<uint32_t> readErrors{0}, usbPacketErrors{0};
    int measuredRate() const;

    // Recording: X press calls startRecording(); poll finishRecording() from the UI thread.
    bool startRecording();
    float recordedSeconds() const;
    bool recording() const { return recState != 0; }
    bool finishRecording(std::string* result);   // true once, when a file was saved or failed

    // Real-time consumer of every captured block. Called on the capture thread; must not block.
    typedef void (*Sink)(const int16_t* s, int frames, int channels);
    std::atomic<Sink> sink{nullptr};
    void (*onRunB)() = nullptr;        // called on the capture thread before streaming (thread priority)
    std::atomic<int> input{INPUT_GUITAR};  // route B: which device; read when route B starts
    std::atomic<int> usbMs{8};         // route B: milliseconds per USB transfer, 1 to 8; read when route B starts
    std::atomic<uint32_t> usbLate{0};  // gaps between transfers long enough to have lost input
    const char* filePrefix = "phase1";

    // RUN_MIC: the microphone through the PS4's own system, 16 kHz, turned into 48 kHz here. Read over USB, or in the
    // system's 48 kHz mode, this microphone loses sound; this way it is clean (owner's PS4, 2026-12-28).
    std::atomic<int> blockFrames{0};       // RUN_MIC: 48 kHz samples that arrive at once
    std::atomic<int> present[INPUT_COUNT] = {{-1}, {-1}};  // plugged in? -1 unknown. Not refreshed while route B streams.
    void (*loadAudioIn)() = nullptr;       // called before the first RUN_MIC, to fill in `ain`

    static int64_t nowUs();
private:
    struct Config { bool hq = false; uint32_t type = 0, len = 256, freq = 0, fmt = 0; };
    struct Probe { int peak = 0, rate = 0, blocks = 0, errors = 0, firstRc = 0, lastRc = 0, silent = 0; };
    static const int kRecFrames = 48000 * 10, kPkts = 8, kXfers = 16, kPktLen = 100;

    void worker();
    void watch();
    bool enumerate(bool logAll);
    void describe();                    // logs what every other USB device says about itself
    int deviceCount = -1;
    int32_t openPort(const Config& c);
    Probe probe(int32_t h, const Config& c);
    bool scanA();
    void runA();
    void runB();
    int32_t setupB(void* h);
    void runMic();
    void prepareMic();
    void logCableControls(void* h);
    static std::string describe(const Config& c);
    int micTry = 0;                                // which port type to use next
    void setStatus(const std::string& s);
    void begin(int rate, int channels);
    void process(const int16_t* s, int frames);    // real-time path: no locks, files, logs or allocation
    static void isoDone(void* t);

    std::atomic<Route> want{IDLE};
    std::atomic<bool> capturing{false};
    std::mutex statusLock, usbLock;
    std::string statusText = "Starting";
    Config best;
    bool haveBest = false;
    std::atomic<int> rate{0}, channels{1};
    std::atomic<int64_t> frames{0}, firstUs{0};
    std::atomic<int> recState{0};                  // 0 idle, 1 recording, 2 full
    std::atomic<int> recPos{0};
    int64_t recStart = 0, recT0 = 0, recT1 = 0;
    int recT0Frames = 0;
    int16_t rec[kRecFrames * 2];
    alignas(16) uint8_t block[65536];
    alignas(64) uint8_t iso[kXfers][kPkts * kPktLen];
    IsoLayout layout{};
    std::atomic<int> inflight{0};
    std::atomic<bool> stopIso{false};
    int pkts = kPkts;                              // packets per transfer in this run
    int64_t lastIsoUs = 0;
    int packetLen = kPktLen;
};
extern Capture g_cap;
bool writeWav(const char* path, const int16_t* s, int frames, int channels, int rate);
int pickRate(int nominal, int measured);
