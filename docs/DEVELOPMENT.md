# Development notes

A homebrew guitar recorder for a jailbroken PS4 Pro (firmware 9.03, GoldHEN 2.4), built with the
open-source OpenOrbis PS4 Toolchain v0.5.4.

| Phase | Status |
|---|---|
| 0 Feasibility, hello world | Confirmed on the PS4 by the owner: all functions worked, both input libraries loaded |
| 1 Input proof | Confirmed on the PS4: route B (direct USB) records the cable at 48 kHz without gaps. Route A (sceAudioIn) opens only at 16 kHz and stays silent. |
| 2 Live monitoring | Confirmed on the PS4 with controller headphones: clean, about 10 ms estimated inside the PS4. |
| 3 Amp sim | Confirmed on the PS4: amp takes at most 0.43 ms of each 5.33 ms block, recordings clean. 3 late blocks in 3 minutes, so Fastest mode now leaves 3 ms instead of 2. |
| 4 Couch recorder | 01.00 confirmed on the PS4: recording, overdubs, playback, export to `/data`. 01.02 (microphone, repeat exports) not yet tested. USB stick export not yet tested. |
| 5 Couch Studio | Waveforms, skipping and guitar recording confirmed on the PS4. The 16 kHz microphone route in 1.04 was clean in a test recording on the PS4; the finished feature is new. |

## Build

    ./build.sh 5        # or 0 to 4
    ./tests/run.sh      # PC tests, about 30 seconds

The first run downloads the tools into `.tools/` (no root needed, Ubuntu x86_64). The PKG is written to `dist/`.
`build/phase0/screen-preview.png` is a PC rendering of the screen with made-up values.

## Install (Phase 0)

1. Copy `dist/IV0000-CRCD00000_00-COUCHRECPHASE000.pkg` to the top level of an exFAT USB stick.
2. Plug it into the PS4 with GoldHEN running.
3. Settings > Debug Settings > Package Installer (some versions: Debug Settings > Game > Package Installer).
   If the list is empty, set the package source to USB.
4. Select the file, wait for the install to finish, and start "Couch Recorder - Phase 0".

## Controls (Phase 0)

| Button | Action |
|---|---|
| X | Adds one to the counter |
| Square | Loads libSceAudioIn and libSceUsbd and looks up their functions. Opens no audio port or USB device. |
| PS | Home menu; close the app from there with Options > Close Application |

## Phase 1

Install `dist/IV0000-CRCD00001_00-COUCHRECPHASE001.pkg` the same way. It installs beside Phase 0.

| Button | Action |
|---|---|
| X | Record 10 seconds |
| Triangle | Scan route A (system audio) again; the first scan starts by itself |
| Circle | Use or restart route B (direct USB) |

Route B may detach the PS4's own audio driver from the cable, through the USB library, and hands it back when it stops.
If the cable then misbehaves, unplug it and plug it back in.

The source check passes on route A only if sound stops when the cable is unplugged and returns when it is replugged.
Recordings: `/data/couch-recorder/recordings/`. Check one on a PC with `python3 tools/check_wav.py file.wav`.

## Phase 2

Install `dist/IV0000-CRCD00002_00-COUCHRECPHASE002.pkg`. Route B feeds a lock-free ring, which a real-time thread
plays on the PS4's main audio output (HDMI, optical, and controller headphones set to "All Audio").

| Button | Action |
|---|---|
| D-pad up/down, left/right | Choose a setting, change it |
| X | Record 10 seconds of both the guitar and the output |
| Triangle | Mute |
| Square | Zero the counters |

The delay shown is an estimate: 1 ms USB frame + USB block + buffered samples + two output blocks (three in Safe
mode; Fastest saves the time it holds back). The port refuses blocks under 256 samples (tested: 0x80260006). It leaves out the TV, soundbar or controller link. That the port holds one waiting block comes from shadPS4.

The cable and the PS4 output have separate clocks, so playback speed is adjusted by at most 0.2% to keep the
buffer level. Recordings of the guitar are taken before this.

## Phase 3

Install `dist/IV0000-CRCD00003_00-COUCHRECPHASE003.pkg`.

| Button | Action |
|---|---|
| L1 / R1 | Clean, Crunch, High gain |
| D-pad | Choose a control, change it (hold to repeat) |
| Circle | Amp on or off |
| X | Record 10 seconds, dry (mono) and through the amp (stereo) |
| Triangle / Square | Mute / reset this sound (zero the counters in audio setup) |
| Options | Audio setup: the Phase 2 buffer settings |

Your own cab impulse responses: put WAV files (16, 24 or 32-bit, any usual rate) in `/data/couch-recorder/irs/` and
restart the app. The first 43 ms is used. Use only files whose license allows it.

The amp is in `src/dsp/`: plain C++ with no PS4 code, written for this project. The two built-in cabs are synthesised by
`makeCab`; no recorded or third-party impulse response is included.

    ./tests/amp.sh [guitar.wav]                              # amp tests
    build/tests/amp_wav in.wav out.wav 1 [cab.wav] [2=7.5]   # hear a take through sound 1 with drive 7.5 (tools/amp_wav.cpp)

## Phase 4: the couch recorder

Install `dist/IV0000-CRCD00004_00-COUCHRECPHASE004.pkg`. It appears as "Couch Recorder".

| Button | Action |
|---|---|
| Square | Record (a new take, or the next free track of the selected take), stop |
| X | Play the selected take, stop |
| Options | Start a new take |
| L1 / R1 | Page: Record, Amp, Effects, Takes, Setup |
| D-pad | Choose, change (hold to repeat) |
| Touchpad press | Mute everything |
| Triangle | Record page: mute track. Amp, Effects: amp on/off. Takes: delete (asks first) |
| Circle | Record page: delete track (asks first). Amp, Effects: reset the sound. Takes: export. Setup: zero the counters |

**Overdubs** are shifted earlier by the delay inside the PS4 plus the *Listening delay* on the Setup page, which covers
the headphones, TV or soundbar. *Measure it* plays 8 beeps and finds that delay by itself if the headphone is held
against the guitar's pickups. Otherwise set it by hand: raise it if overdubs play back late.

**Microphone:** *Input* on the Record page switches between the guitar cable and a Logitech USB microphone (046d:0a03, as sold
with Rock Band), one at a time. Its descriptors, read on the PS4: 16-bit mono up to 48 kHz, interface 1 alternate 1, endpoint
0x82, 96-byte packets, feature unit 8. Other models are logged but not used; add them to `kInputs` in `capture.cpp`.
The Vocal sound has a compressor in place of drive, and no cab. Use headphones, or the microphone can squeal.

**On disk**, under `/data/couch-recorder/`: `takes/Take 001/track1-dry.wav` (mono), `track1-amp.wav` (stereo) and
`take.txt` (tempo, volumes). `settings.txt` keeps the sounds and setup. Files are valid WAVs even after a crash.

**Export** writes a mix plus every track, dry and through the amp, to `Couch Recorder/Take 001/` on a USB stick, or to
`/data/couch-recorder/exports/Take 001/` for FTP. It never overwrites an earlier export.

Code: `src/recorder/` (disk, tracks, timing) and `src/phase4/app.cpp` (controls) have no PS4 code. `./tests/recorder.sh` tests them.

## Couch Studio

Install `dist/IV0000-CRCD00005_00-COUCHSTUDIO00001.pkg`. It installs beside Couch Recorder and uses the same `takes/`
folder, so both show the same takes, and deleting one in either app deletes it for both. Its settings are its own
(`studio.txt`, copied from the recorder's on the first start). Differences from Couch Recorder:

| Button | Action |
|---|---|
| L2 / R2 | Back / forward 5 seconds, also while playing (hold to repeat) |
| Left stick press | Back to the start |
| X | Play from the playhead, pause |
| Square | Record from the playhead, on the next free track |
| Tracks page | Up/down: track, input or zoom. Left/right: track volume, or change the input or zoom |

A track recorded part-way in is saved with silence before it, so all files in a take start together. Waveforms are read
from the takes in the background and never written to disk. `./tests/studio.sh` tests the controls.

## Files

Logs: `/data/couch-recorder/logs/phase0-<UTC date>-<time>.log`, or the same folder on a USB stick if `/data`
is not writable. The screen shows the path in use. GoldHEN's FTP server uses port 2121.
If the file is not at that path over FTP, look under `/mnt/sandbox/CRCD00000_000/data/`.

## Input evidence

Cable (published `lsusb -v` of 12ba:00ff, https://bugs.launchpad.net/qemu/+bug/1301047): USB Audio Class 1,
full speed, one channel, 16-bit, 8000 to 48000 Hz. Audio is interface 1, alternate setting 1, isochronous IN
endpoint 0x82, 100-byte maximum packet, 1 ms interval. At 48 kHz that is 96 bytes per packet.

| Item | Best source | Confidence |
|---|---|---|
| `sceAudioInOpen(user, type, index, len, freq, param)` | shadPS4 `audioin.h` (emulator; facts only, no code copied). OpenOrbis has the names but no arguments. | Medium |
| Types 0 voice chat, 1 general, 5 voice recognition; formats 0 mono, 2 stereo; 16000 or 48000 Hz | shadPS4 `audioin.h` and `audioin.cpp` | Medium |
| AudioIn error codes 0x80260101 to 0x8026010C | shadPS4 `audioin_error.h` | Medium |
| libSceUsbd follows libusb 1.0 | OpenOrbis `Usbd.h`, `_types/libusb.h`; ps4-usb-net uses it for bulk transfers | Good |
| Isochronous transfers from an app | Exported by name; no working public PS4 example found | Unknown |

Header trap: OpenOrbis `Usbd.h` declares `sceUsbdFillIsoTransfer` without `num_iso_packets`. libusb and shadPS4
both have it. Calling it as declared would shift every later argument.

Layout trap: `libusb_transfer` in FreeBSD 9 (the PS4's base system) differs from the OpenOrbis header. Route B
finds the real layout at run time from a transfer the library filled in, and stops if it does not recognise it.
All guessed signatures are in `src/common/capture.h`. On the owner's PS4 the layout is the current libusb one.

Clock trap: the toolchain's `time.h` has Linux clock numbers. `CLOCK_MONOTONIC` (1) is CPU time on the PS4 (shadPS4
`time.h`), so the Phase 1 PKG and Phase 2 PKG 01.00 showed rates about 2.5 times too high and
unreliable late and gap counts. The app now uses `sceKernelGetProcessTime`, chosen by build.sh's `COUCH_PS4` because the
toolchain headers undefine `__FreeBSD__`. The build fails if the wrong clock is linked, and the log checks its speed.

## Known limitations

- **Microphone (2026-12-28):** read over USB, it loses at least 2 ms after every transfer on the owner's PS4 (half the sound
  with 60 ms transfers). In the system's 48 kHz mode (sceAudioInHqOpen, stereo, 128 frames) about a quarter of every block is
  junk. The system's 16 kHz mode (sceAudioInOpen type 0 or 1, mono, 256 frames) was clean: no gaps or jumps in 2.5 s
  of speech. Couch Studio 1.04 and Couch Recorder 1.03 use that. Nothing above 8 kHz is recorded.
- The PS4 does not set the microphone's rate again when a port opens, so never leave it at anything but 48000 Hz.
- With no sign of the chosen input and the other one plugged in, Couch Studio switches to it. R3 swaps inputs by hand.
- The output ran at half speed in Fastest mode with 512 or 1024-frame blocks. Fixed in Couch Studio 1.01 and
  Couch Recorder 1.03.
- `access()` does not see existing folders on the PS4; use `mkdir` or open the file instead.
- Whether the app may write to a USB stick is unknown. If it can't, exports go to `/data/couch-recorder/exports/`.
- A track can be 30 minutes long. Recorded tracks can't be re-amped in the app yet, but the dry files are kept.
- Phase 3 only: changes to a sound are lost when the app closes.
- Video memory type 3, protection 0x33 and pixel format 0x80000000 are undocumented values from the OpenOrbis sample.
- Log times are UTC.

## Third-party parts

- OpenOrbis PS4 Toolchain, including its own open-source stub modules (`src/modules`), packaged in the PKG
- `stb_truetype.h`, `stb_image_write.h`: public domain or MIT
- Gontserrat font: SIL Open Font License, `assets/fonts/OFL.txt`
