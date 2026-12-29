// Loads a cab impulse response from a WAV file. Not for the audio thread.
#pragma once
#include <string>
#include "amp.h"
// 16, 24 or 32-bit PCM or 32-bit float, any channel count (uses the first), 8 to 192 kHz.
bool loadCab(const char* path, CabIr* out, std::string* error);
