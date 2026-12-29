// Loads the PS4 input libraries by name and fills g_cap's function tables.
#pragma once
void loadInputApis(bool audioIn);  // libSceUsbd always, libSceAudioIn if asked
void loadAudioInApi();              // libSceAudioIn alone, once
