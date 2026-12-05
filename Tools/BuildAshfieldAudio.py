"""Synthesize authentic original match audio cues (48 kHz 16-bit mono WAV, deterministic).

Produces:
  - SW_Whistle.wav : referee pea-whistle trill (throw-in, fouls, halftime, full-time)
  - SW_Tackle.wav  : padded shoulder & hurley clash thud
  - SW_NetHit.wav  : taut goal / ball-stop net impact ripple

No footstep sounds are generated (running/walking remain silent by design).
"""

import argparse
import math
import wave
from pathlib import Path
import numpy as np

SR = 48000


def write_wav(path: Path, samples: np.ndarray):
    path.parent.mkdir(parents=True, exist_ok=True)
    peak = max(float(np.abs(samples).max()), 1e-6)
    pcm = np.clip(samples / peak * 0.88, -1.0, 1.0)
    data = (pcm * 32767.0).astype("<i2")
    with wave.open(str(path), "wb") as wf:
        wf.setnchannels(1)
        wf.setsampwidth(2)
        wf.setframerate(SR)
        wf.writeframes(data.tobytes())
    print(f"Wrote {path.name} ({len(samples)/SR:.2f}s)")


def make_whistle():
    dur = 0.48
    t = np.linspace(0.0, dur, int(SR * dur), endpoint=False, dtype=np.float64)
    rng = np.random.default_rng(101)
    # Classic Fox/Acme pea-whistle: ~2.86 kHz + 3.04 kHz dual carrier FM/AM modulated by ~33 Hz pea flutter
    pea = 0.5 + 0.5 * np.sin(2 * math.pi * 33.5 * t + 0.4 * np.sin(2 * math.pi * 6.0 * t))
    freq = 2870.0 + 95.0 * np.sin(2 * math.pi * 33.5 * t) + 18.0 * np.sin(2 * math.pi * 4.5 * t)
    phase = 2 * math.pi * np.cumsum(freq) / SR
    tone = 0.65 * np.sin(phase) + 0.22 * np.sin(phase * 1.062) + 0.14 * np.sin(phase * 2.0)
    # Filtered breath air hiss
    white = rng.standard_normal(len(t))
    fft = np.fft.rfft(white)
    freqs = np.fft.rfftfreq(len(t), 1.0 / SR)
    band = np.exp(-0.5 * ((freqs - 3100.0) / 900.0) ** 2)
    breath = np.fft.irfft(fft * band, n=len(t))
    breath = breath / max(np.abs(breath).max(), 1e-6) * 0.16
    env = np.minimum(1.0, t / 0.025) * np.minimum(1.0, (dur - t) / 0.055)
    sig = (tone * (0.58 + 0.42 * pea) + breath) * env
    return sig


def make_tackle():
    dur = 0.24
    t = np.linspace(0.0, dur, int(SR * dur), endpoint=False, dtype=np.float64)
    rng = np.random.default_rng(202)
    # Solid padded body thump (95 -> 52 Hz pitch drop) + crisp ash-stick clack transient
    f_body = 52.0 + 58.0 * np.exp(-t / 0.028)
    body = np.sin(2 * math.pi * np.cumsum(f_body) / SR) * np.exp(-t / 0.052) * 0.85
    # Crisp wood/pad impact noise burst
    noise = rng.standard_normal(len(t))
    fft = np.fft.rfft(noise)
    freqs = np.fft.rfftfreq(len(t), 1.0 / SR)
    wood_band = np.exp(-0.5 * ((freqs - 950.0) / 550.0) ** 2) + 0.6 * np.exp(-0.5 * ((freqs - 240.0) / 140.0) ** 2)
    clack = np.fft.irfft(fft * wood_band, n=len(t))
    clack = clack / max(np.abs(clack).max(), 1e-6) * np.exp(-t / 0.024) * 0.72
    attack = np.minimum(1.0, t / 0.003)
    return (body + clack) * attack


def make_net_hit():
    dur = 0.32
    t = np.linspace(0.0, dur, int(SR * dur), endpoint=False, dtype=np.float64)
    rng = np.random.default_rng(303)
    # Taut mesh thump + quick braided-cord rustle
    thump = np.sin(2 * math.pi * 155.0 * t * np.exp(-t * 1.4)) * np.exp(-t / 0.036) * 0.55
    noise = rng.standard_normal(len(t))
    fft = np.fft.rfft(noise)
    freqs = np.fft.rfftfreq(len(t), 1.0 / SR)
    rustle_band = np.exp(-0.5 * ((freqs - 1850.0) / 1100.0) ** 2) * (freqs > 250.0)
    rustle = np.fft.irfft(fft * rustle_band, n=len(t))
    rustle = rustle / max(np.abs(rustle).max(), 1e-6) * np.exp(-t / 0.085) * (0.7 + 0.3 * np.sin(2 * math.pi * 24.0 * t))
    attack = np.minimum(1.0, t / 0.005)
    return (thump + rustle * 0.78) * attack


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    write_wav(args.out / "SW_Whistle.wav", make_whistle())
    write_wav(args.out / "SW_Tackle.wav", make_tackle())
    write_wav(args.out / "SW_NetHit.wav", make_net_hit())


if __name__ == "__main__":
    main()
