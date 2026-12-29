// Runs a 16-bit mono 48 kHz WAV through the amp on the PC.
// amp_wav in.wav out.wav <preset 0-2 | -1 bypass> [cab.wav] [param=value ...]     params are numbered as in amp.h
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
#include "../src/common/capture.h"
#include "../src/dsp/amp.h"
#include "../src/dsp/ir_loader.h"
int main(int c, char** v) {
    if (c < 4) return 1;
    FILE* f = fopen(v[1], "rb");
    if (!f) return 1;
    fseek(f, 44, SEEK_SET);
    std::vector<int16_t> x(1 << 22);
    size_t n = fread(x.data(), 2, x.size(), f);
    fclose(f);
    static Amp a;
    int p = atoi(v[3]);
    if (p < 0) a.bypass = true; else a.load(kPresets[p]);
    static CabIr ir;
    makeCab(kPresets[p < 0 ? 0 : p].cab, &ir);
    for (int i = 4; i < c; i++) {
        std::string e;
        if (strchr(v[i], '=')) a.set(atoi(v[i]), atof(strchr(v[i], '=') + 1));
        else if (!loadCab(v[i], &ir, &e)) { fprintf(stderr, "%s\n", e.c_str()); return 1; }
    }
    a.setCab(ir);
    std::vector<float> z(4800), in(n), l(n), r(n);
    a.process(z.data(), l.data(), r.data(), 4800);
    for (size_t i = 0; i < n; i++) in[i] = x[i] / 32768.0f;
    double sum = 0; float pk = 0, red = 1;
    std::vector<int16_t> o(n * 2);
    for (size_t i = 0; i < n; i += 256) { a.process(&in[i], &l[i], &r[i], n - i < 256 ? n - i : 256); red = fminf(red, a.reduction); }
    for (size_t i = 0; i < n; i++) {
        sum += l[i] * l[i]; pk = fmaxf(pk, fabsf(l[i]));
        o[i * 2] = lrintf(l[i] * 32767); o[i * 2 + 1] = lrintf(r[i] * 32767);
    }
    printf("%-9s rms %.1f dBFS  peak %.1f  deepest limiting %.1f dB\n", p < 0 ? "bypass" : kPresets[p].name, 10 * log10(sum / n + 1e-12),
           20 * log10f(pk + 1e-9f), 20 * log10f(red));
    return writeWav(v[2], o.data(), n, 2, 48000) ? 0 : 1;
}
