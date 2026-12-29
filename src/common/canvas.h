// Portable software canvas: no PS4 headers, so screens can be previewed on a PC.
#pragma once
#include <stdint.h>
#include <string>
#include <vector>

struct Canvas {
    static const int W = 1920, H = 1080;
    std::vector<uint32_t> px = std::vector<uint32_t>(W * H);  // 0xAARRGGBB

    bool loadFont(const char* path);
    void clear(uint32_t rgb);
    void rect(int x, int y, int w, int h, uint32_t rgb);
    // y is the text baseline. Returns the x position after the last glyph.
    int text(int x, int y, int size, uint32_t rgb, const std::string& s);
};
