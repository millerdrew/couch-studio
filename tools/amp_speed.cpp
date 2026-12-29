// Times the amp per 256-sample block, by voice and cab length.
#include <math.h>
#include <stdio.h>
#include <algorithm>
#include <chrono>
#include "../src/dsp/amp.h"
int main() {
    for (int v = 0; v < 3; v++) for (int len : {0, 1536, 2048}) {
        static Amp* a; delete a; a = new Amp; a->load(kPresets[v]);
        static CabIr c; makeCab(CAB_4X12, &c); c.len = len; a->setCab(c);
        float in[256], l[256], r[256]; double best = 1e9;
        for (int b = 0; b < 4000; b++) {
            for (int i = 0; i < 256; i++) in[i] = 0.3f * sinf((b * 256 + i) * 0.0144f);
            auto t = std::chrono::steady_clock::now(); a->process(in, l, r, 256);
            best = std::min(best, std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count());
        }
        printf("%-9s cab %4d: %.0f us\n", kPresets[v].name, len, best * 1e6);
    }
}
