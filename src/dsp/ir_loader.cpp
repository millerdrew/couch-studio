#include "ir_loader.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <vector>

static uint32_t u32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

bool loadCab(const char* path, CabIr* out, std::string* error) {
    auto fail = [&](const char* why) { *error = why; return false; };
    FILE* f = fopen(path, "rb");
    if (!f) return fail("cannot open the file");
    std::vector<uint8_t> d;
    uint8_t tmp[4096];
    for (size_t n; (n = fread(tmp, 1, sizeof tmp, f)) > 0 && d.size() < (8u << 20);) d.insert(d.end(), tmp, tmp + n);
    fclose(f);
    if (d.size() < 12 || memcmp(&d[0], "RIFF", 4) || memcmp(&d[8], "WAVE", 4)) return fail("not a WAV file");
    int fmt = 0, ch = 0, bits = 0;
    uint32_t rate = 0;
    size_t data = 0, bytes = 0;
    for (size_t p = 12; p + 8 <= d.size();) {
        size_t n = u32(&d[p + 4]), left = d.size() - p - 8;
        if (!memcmp(&d[p], "fmt ", 4) && n >= 16 && left >= n) {
            const uint8_t* q = &d[p + 8];
            fmt = q[0] | q[1] << 8; ch = q[2] | q[3] << 8; rate = u32(q + 4); bits = q[14] | q[15] << 8;
            if (fmt == 0xFFFE && n >= 26) fmt = q[24] | q[25] << 8;
        } else if (!memcmp(&d[p], "data", 4)) { data = p + 8; bytes = n < left ? n : left; break; }
        if (n > left) break;
        p += 8 + n + (n & 1);
    }
    bool ok = (fmt == 1 && (bits == 16 || bits == 24 || bits == 32)) || (fmt == 3 && bits == 32);
    if (!ok || ch < 1 || ch > 16 || rate < 8000 || rate > 192000) return fail("unsupported WAV format");
    size_t frame = ch * bits / 8, n = bytes / frame, most = rate / 2;
    if (n < 16) return fail("no sound in the file");
    if (n > most) n = most;
    std::vector<float> x(n);
    float top = 0;
    for (size_t i = 0; i < n; i++) {
        const uint8_t* q = &d[data + i * frame];
        float v;
        if (fmt == 3) { uint32_t u = u32(q); memcpy(&v, &u, 4); }
        else if (bits == 16) v = (int16_t)(q[0] | q[1] << 8) / 32768.0f;
        else if (bits == 24) v = (int32_t)((uint32_t)(q[0] << 8 | q[1] << 16) | (uint32_t)q[2] << 24) / 2147483648.0f;
        else v = (int32_t)u32(q) / 2147483648.0f;
        if (!isfinite(v)) return fail("the file has invalid samples");
        x[i] = v;
        if (fabsf(v) > top) top = fabsf(v);
    }
    if (top < 1e-6f) return fail("the file is silent");
    // Leading silence would be pure delay, so start just before the first real sound.
    size_t start = 0;
    while (fabsf(x[start]) < top * 0.02f) start++;
    start = start > 4 ? start - 4 : 0;
    *out = CabIr();
    const double step = rate / (double)Amp::kFs, cut = step > 1 ? 1 / step : 1;
    for (int i = 0; i < CabIr::kMax; i++) {
        double pos = start + i * step;
        if (pos > n - 1) break;
        double s = 0;
        const int half = (int)(24 / cut);
        for (int k = (int)pos - half + 1; k <= (int)pos + half; k++) {
            if (k < 0 || k >= (int)n) continue;
            double t = pos - k, a = t * cut * M_PI, w = cos(t / half * M_PI / 2);
            s += x[k] * (fabs(a) < 1e-9 ? 1 : sin(a) / a) * w * w * cut;
        }
        out->h[i] = (float)s;
        out->len = i + 1;
    }
    finishCab(out);
    return true;
}
