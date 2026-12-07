#!/usr/bin/env python3
"""Median voiced F0 of decoded Lara Waves (docs/formats/AUDIO.md §9.16).

  OU_GAME_DIR=... ou-lara-voice --waves --wav DIR > lara_voice.tsv
  lara_voice_f0.py DIR [--tsv lara_voice.tsv --outfit lara_casual]

Prints per Wave: file, rate, frames, duration, voiced fraction, median F0 (Hz). Normalised autocorrelation on 40 ms frames, voiced
= peak >= 0.5 within 90..600 Hz and frame RMS above -50 dBFS. Needs numpy.
"""
import argparse, glob, os, struct, sys
import numpy as np

def read_wav(path):
    d = open(path, 'rb').read()
    ch, rate = struct.unpack_from('<HI', d, 22)
    return rate, ch, np.frombuffer(d, '<i2', offset=44).astype(np.float32) / 32768

def f0(x, rate, lo=90, hi=600):
    n = int(0.04 * rate); hop = n // 2; out = []
    kmin, kmax = int(rate / hi), int(rate / lo)
    for s in range(0, len(x) - n, hop):
        f = x[s:s + n] - x[s:s + n].mean()
        if np.sqrt((f * f).mean()) < 0.003: continue
        spec = np.fft.rfft(f, 2 * n); ac = np.fft.irfft(spec * np.conj(spec))[:kmax + 1]
        if ac[0] <= 0: continue
        ac = ac / ac[0]; k = kmin + int(np.argmax(ac[kmin:kmax]))
        if ac[k] >= 0.5: out.append(rate / k)
    return out, max(1, (len(x) - n) // hop)

def analyse(path):
    rate, ch, x = read_wav(path)
    v, frames = f0(x, rate)
    return rate, len(x) // ch, len(v) / frames, float(np.median(v)) if v else 0.0

if __name__ == '__main__':
    ap = argparse.ArgumentParser(); ap.add_argument('dir'); ap.add_argument('--glob', default='*.wav'); a = ap.parse_args()
    for p in sorted(glob.glob(os.path.join(a.dir, a.glob))):
        rate, n, vf, m = analyse(p)
        print(f'{os.path.basename(p)}\t{rate}\t{n}\t{n / rate:.2f}s\tvoiced {vf:.2f}\tF0 {m:.0f}')
