#!/usr/bin/env python3
"""Reports level, gaps and bandwidth of a 16-bit WAV recording."""
import array, cmath, math, sys, wave

def fft(x):
    n = len(x)
    if n == 1: return x
    a, b = fft(x[::2]), fft(x[1::2])
    t = [cmath.exp(-2j * math.pi * k / n) * b[k] for k in range(n // 2)]
    return [a[k] + t[k] for k in range(n // 2)] + [a[k] - t[k] for k in range(n // 2)]

w = wave.open(sys.argv[1]); ch, rate, n = w.getnchannels(), w.getframerate(), w.getnframes()
s = array.array('h', w.readframes(n))[::ch]
db = lambda v: 20 * math.log10(v / 32768) if v else -math.inf
print(f"{rate} Hz, {ch} ch, {n / rate:.2f} s")
if not s: sys.exit("EMPTY")
peak = max(abs(v) for v in s)
print(f"peak {db(peak):.1f} dBFS, rms {db(math.sqrt(sum(v * v for v in s) / len(s))):.1f} dBFS, clipped {sum(abs(v) >= 32767 for v in s)}")
run = longest = gaps = 0
for v in s:
    if v == 0: run += 1; longest = max(longest, run); gaps += run == 32
    else: run = 0
print(f"runs of 32+ zero samples: {gaps}, longest {longest} (many suggest dropouts)")
N = 4096
bands = [(0, 1000), (1000, 4000), (4000, 7500), (8500, 16000), (16000, 24000)]
tot = [0.0] * len(bands)
for i in range(16):
    o = i * max(0, len(s) - N) // 16
    b = s[o:o + N]
    if len(b) < N: break
    f = fft([v * (0.5 - 0.5 * math.cos(2 * math.pi * k / N)) for k, v in enumerate(b)])
    for j, (lo, hi) in enumerate(bands):
        tot[j] += sum(abs(f[k]) ** 2 for k in range(int(lo * N / rate), min(N // 2, int(hi * N / rate))))
for (lo, hi), e in zip(bands, tot): print(f"  {lo:>5}-{hi:<5} Hz: {10 * math.log10(e / max(tot) + 1e-15) if max(tot) else -150:6.1f} dB")
print("If everything above 8 kHz is far below the rest, the system is feeding voice-quality (16 kHz) audio.")
