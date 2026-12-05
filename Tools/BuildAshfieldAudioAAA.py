"""Synthesize layered AAA match audio cues for Ashfield Park (48 kHz 16-bit mono WAV, deterministic).

Produces:
  - SW_CrowdAttackSwell.wav : seamlessly looping rising-tension crowd swell bed
  - SW_CrowdNearMiss.wav    : collective stadium gasp and groan on near miss / save / post
  - SW_CrowdGoalRoar.wav    : explosive championship goal eruption and terrace roar
  - SW_HurleyHook.wav       : crisp Irish ash-on-ash hurley hook and stick clash
  - SW_HandPass.wav         : tight stitched-leather sliotar palm slap
  - SW_TurfSkid.wav         : sharp braking wet-turf shear skid (hard stops only)
  - SW_WhistleDouble.wav    : authoritative referee double pea-whistle blast
  - SW_WhistleFullTime.wav  : iconic GAA short-short-long full-time pea-whistle cadence
  - SW_StadiumPAChime.wav   : classic stadium PA 3-note announcement chime with terrace echo

CRITICAL RULE: Zero walking/running footstep audio is generated.
"""

import argparse
import math
import wave
from pathlib import Path
import numpy as np

SR = 48000


def write_wav(path: Path, samples: np.ndarray, peak_target: float = 0.88) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    # Soft-clip limiter before normalization so transients stay punchy and never digitally clip.
    arr = np.asarray(samples, dtype=np.float64)
    arr -= np.mean(arr)
    peak = max(float(np.abs(arr).max()), 1e-6)
    normalized = arr / peak * peak_target
    pcm = np.clip(np.tanh(normalized * 1.12) / math.tanh(1.12), -0.96, 0.96)
    data = (pcm * 32767.0).astype("<i2")
    with wave.open(str(path), "wb") as wf:
        wf.setnchannels(1)
        wf.setsampwidth(2)
        wf.setframerate(SR)
        wf.writeframes(data.tobytes())
    rms = float(np.sqrt(np.mean(pcm * pcm)))
    print(f"Wrote {path.name:<28} ({len(arr) / SR:.2f}s, peak={float(np.abs(pcm).max()):.3f}, rms={rms:.3f})")


def band_noise(rng: np.random.Generator, n: int, center_hz: float, bw_hz: float, low_cut: float = 20.0) -> np.ndarray:
    white = rng.standard_normal(n)
    spec = np.fft.rfft(white)
    freqs = np.fft.rfftfreq(n, 1.0 / SR)
    shape = np.exp(-0.5 * ((freqs - center_hz) / max(bw_hz, 1.0)) ** 2)
    shape *= 1.0 - np.exp(-((freqs / max(low_cut, 1.0)) ** 4))
    out = np.fft.irfft(spec * shape, n=n)
    std = max(float(np.std(out)), 1e-6)
    return out / std


def bandpass_signal(sig: np.ndarray, low_hz: float, high_hz: float) -> np.ndarray:
    n = len(sig)
    spec = np.fft.rfft(sig)
    freqs = np.fft.rfftfreq(n, 1.0 / SR)
    hp = 1.0 - np.exp(-((freqs / max(low_hz, 1.0)) ** 3))
    lp = np.exp(-((freqs / max(high_hz, 1.0)) ** 3))
    return np.fft.irfft(spec * hp * lp, n=n)


def add_stadium_echo(sig: np.ndarray, taps: list[tuple[float, float, float]]) -> np.ndarray:
    """Apply subtle distant terrace slapback reflections: list of (delay_s, gain, lp_hz)."""
    out = sig.copy()
    n = len(sig)
    for delay_s, gain, lp_hz in taps:
        shift = int(round(delay_s * SR))
        if 0 < shift < n:
            wet = bandpass_signal(sig, 140.0, lp_hz)
            out[shift:] += wet[: n - shift] * gain
    return out


def make_seamless_loop(sig: np.ndarray, xfade_s: float = 0.8) -> np.ndarray:
    """Equal-power crossfade tail onto head so the returned clip loops with zero audible seam."""
    xf = min(int(round(xfade_s * SR)), len(sig) // 4)
    body = sig[: len(sig) - xf].copy()
    tail = sig[len(sig) - xf :]
    fade = np.linspace(0.0, 1.0, xf, endpoint=False)
    w_head = np.sin(0.5 * math.pi * fade)
    w_tail = np.cos(0.5 * math.pi * fade)
    body[:xf] = body[:xf] * w_head + tail * w_tail
    return body


def make_crowd_attack_swell() -> np.ndarray:
    # 8.8s generated -> 0.8s equal-power loop wrap -> exact 8.0s seamless loop
    dur = 8.8
    n = int(SR * dur)
    t = np.arange(n, dtype=np.float64) / SR
    rng = np.random.default_rng(1101)

    # Layered human vocal formants + terrace low warmth for rising attacking anticipation
    rumble = band_noise(rng, n, 135.0, 65.0, low_cut=45.0) * 0.42
    chest = band_noise(rng, n, 310.0, 130.0, low_cut=90.0) * 0.56
    vowels = band_noise(rng, n, 680.0, 260.0, low_cut=180.0) * 0.62
    buzz = band_noise(rng, n, 1420.0, 540.0, low_cut=360.0) * 0.44
    air = band_noise(rng, n, 2850.0, 950.0, low_cut=900.0) * 0.22

    # Organic rolling crowd surges (integer harmonics over the 8.0s loop span for continuity)
    loop_t = 2.0 * math.pi * t / 8.0
    surge_a = 0.82 + 0.18 * np.sin(loop_t * 2.0 + 0.4) + 0.08 * np.sin(loop_t * 5.0 - 0.7)
    surge_b = 0.84 + 0.16 * np.sin(loop_t * 3.0 + 1.9) + 0.07 * np.cos(loop_t * 7.0)
    shimmer = 0.88 + 0.12 * np.sin(loop_t * 11.0 + 0.3)

    sig = rumble * surge_a + (chest + vowels) * surge_b + (buzz + air) * shimmer
    sig = bandpass_signal(sig, 65.0, 5200.0)
    return make_seamless_loop(sig, xfade_s=0.8)


def make_crowd_near_miss() -> np.ndarray:
    dur = 2.65
    n = int(SR * dur)
    t = np.arange(n, dtype=np.float64) / SR
    rng = np.random.default_rng(1202)

    # Phase 1: sharp collective gasp ("OOOOHHH!") peaking at 0.28s
    gasp_env = np.minimum(1.0, t / 0.085) * np.exp(-np.maximum(0.0, t - 0.16) / 0.48)
    gasp_f1 = band_noise(rng, n, 520.0, 150.0) * 0.70
    gasp_f2 = band_noise(rng, n, 1080.0, 280.0) * 0.54
    gasp_air = band_noise(rng, n, 2450.0, 750.0) * 0.34
    gasp = (gasp_f1 + gasp_f2 + gasp_air) * gasp_env

    # Phase 2: falling disappointed groan ("aaaahhhh...") from 0.28s -> 2.45s
    groan_t = np.maximum(0.0, t - 0.22)
    groan_env = np.minimum(1.0, groan_t / 0.20) * np.exp(-groan_t / 0.78) * (t >= 0.20)
    groan_low = band_noise(rng, n, 265.0, 95.0) * 0.66
    groan_mid = band_noise(rng, n, 610.0, 210.0) * 0.50
    groan_high = band_noise(rng, n, 1320.0, 420.0) * 0.22
    # Slight descending spectral brightness as crowd settles
    bright_decay = np.exp(-groan_t / 0.55)
    groan = (groan_low + groan_mid * (0.45 + 0.55 * bright_decay) + groan_high * bright_decay) * groan_env

    # Subtle vocal-chord formant warmth across the collective "ohhh"
    ooh_formant = np.sin(2.0 * math.pi * np.cumsum(310.0 - 95.0 * np.minimum(1.0, t / 1.4)) / SR)
    ooh_mod = band_noise(rng, n, 9.0, 6.0, low_cut=1.0)
    vocal_glue = ooh_formant * (0.14 + 0.06 * ooh_mod) * np.minimum(1.0, t / 0.12) * np.exp(-t / 0.85)

    tail_fade = np.minimum(1.0, (dur - t) / 0.22)
    sig = (gasp * 0.92 + groan * 0.88 + vocal_glue) * tail_fade
    sig = add_stadium_echo(sig, [(0.085, 0.22, 2400.0), (0.175, 0.12, 1600.0)])
    return bandpass_signal(sig, 70.0, 5600.0)


def make_crowd_goal_roar() -> np.ndarray:
    dur = 4.80
    n = int(SR * dur)
    t = np.arange(n, dtype=np.float64) / SR
    rng = np.random.default_rng(1303)

    # Explosive eruption envelope: rapid 95ms blast, huge sustained crest 0.2-1.9s, long proud decay
    attack = 1.0 - np.exp(-t / 0.065)
    crest = 0.65 + 0.45 * np.exp(-0.5 * ((t - 0.68) / 0.62) ** 2) + 0.25 * np.exp(-0.5 * ((t - 1.55) / 0.72) ** 2)
    decay = np.exp(-np.maximum(0.0, t - 1.40) / 1.55)
    end_fade = np.minimum(1.0, (dur - t) / 0.42)
    env = attack * crest * decay * end_fade

    # Massive terrace bass thump + cheering vocal chorus + bright exultant crowd wave
    sub_terrace = band_noise(rng, n, 115.0, 55.0, low_cut=40.0) * 0.56
    low_roar = band_noise(rng, n, 290.0, 120.0, low_cut=85.0) * 0.72
    mid_cheer = band_noise(rng, n, 760.0, 310.0, low_cut=200.0) * 0.88
    high_shout = band_noise(rng, n, 1680.0, 620.0, low_cut=480.0) * 0.64
    air_cheer = band_noise(rng, n, 3250.0, 1100.0, low_cut=1100.0) * 0.34

    # Celebratory rolling surges & scattered high-energy cheer bursts
    wave_mod = 0.86 + 0.14 * np.sin(2.0 * math.pi * 1.15 * t) + 0.08 * np.sin(2.0 * math.pi * 2.7 * t + 0.9)
    clap_grain = np.maximum(0.0, band_noise(rng, n, 2200.0, 950.0)) * (
        0.5 + 0.5 * np.sin(2.0 * math.pi * 13.5 * t + 0.5 * np.sin(2.0 * math.pi * 3.1 * t))
    )
    clap_env = np.minimum(1.0, np.maximum(0.0, t - 0.25) / 0.35) * np.exp(-np.maximum(0.0, t - 1.2) / 1.8) * end_fade

    sig = (sub_terrace + low_roar + mid_cheer * wave_mod + high_shout * (0.75 + 0.25 * wave_mod) + air_cheer) * env
    sig += clap_grain * clap_env * 0.16
    sig = add_stadium_echo(sig, [(0.095, 0.25, 2800.0), (0.21, 0.14, 1800.0)])
    return bandpass_signal(sig, 55.0, 6800.0)


def make_hurley_hook() -> np.ndarray:
    dur = 0.26
    n = int(SR * dur)
    t = np.arange(n, dtype=np.float64) / SR
    rng = np.random.default_rng(1404)

    def ash_impact(t_arr: np.ndarray, t0: float, scale: float, pitch_mult: float) -> np.ndarray:
        dt = t_arr - t0
        active = dt >= 0.0
        d = np.maximum(0.0, dt)
        # Authentic seasoned Irish ash timber modes (dry woody clack, zero metallic ring)
        modes = (
            0.52 * np.sin(2.0 * math.pi * 435.0 * pitch_mult * d) * np.exp(-d / 0.017)
            + 0.48 * np.sin(2.0 * math.pi * 1090.0 * pitch_mult * d + 0.4) * np.exp(-d / 0.011)
            + 0.36 * np.sin(2.0 * math.pi * 2240.0 * pitch_mult * d + 1.1) * np.exp(-d / 0.0065)
            + 0.22 * np.sin(2.0 * math.pi * 3550.0 * pitch_mult * d + 2.0) * np.exp(-d / 0.0038)
        )
        crack = (
            band_noise(rng, len(t_arr), 1550.0 * pitch_mult, 920.0, low_cut=260.0) * np.exp(-d / 0.0085) * 0.82
            + band_noise(rng, len(t_arr), 520.0 * pitch_mult, 260.0, low_cut=140.0) * np.exp(-d / 0.016) * 0.55
        )
        env = np.minimum(1.0, d / 0.0014) * active
        return (modes + crack) * env * scale

    # Primary stick-on-stick clack + brief 22ms follow-up timber lock/rattle
    sig = ash_impact(t, 0.003, 1.0, 1.0)
    sig += ash_impact(t, 0.024, 0.44, 1.14)
    sig += ash_impact(t, 0.048, 0.18, 0.93)
    sig *= np.minimum(1.0, (dur - t) / 0.03)
    return bandpass_signal(sig, 140.0, 7600.0)


def make_hand_pass() -> np.ndarray:
    dur = 0.18
    n = int(SR * dur)
    t = np.arange(n, dtype=np.float64) / SR
    rng = np.random.default_rng(1505)

    # Tight cupped-palm thump (fast downward frequency sweep) + stitched-leather slap transient
    palm_freq = 148.0 + 105.0 * np.exp(-t / 0.014)
    palm_thump = np.sin(2.0 * math.pi * np.cumsum(palm_freq) / SR) * np.exp(-t / 0.026) * 0.85

    # Small dense cork-core sliotar pop (~640 Hz damped)
    core_pop = np.sin(2.0 * math.pi * 635.0 * t) * np.exp(-t / 0.009) * 0.34

    # Crisp skin-on-leather slap burst
    slap_mid = band_noise(rng, n, 1380.0, 680.0, low_cut=320.0) * np.exp(-t / 0.012) * 0.78
    slap_hi = band_noise(rng, n, 3100.0, 1100.0, low_cut=1100.0) * np.exp(-t / 0.0065) * 0.46

    env = np.minimum(1.0, t / 0.0018) * np.minimum(1.0, (dur - t) / 0.025)
    sig = (palm_thump + core_pop + slap_mid + slap_hi) * env
    return bandpass_signal(sig, 95.0, 7200.0)


def make_turf_skid() -> np.ndarray:
    # Sharp braking cleat/turf shear skid ONLY — never footsteps!
    dur = 0.38
    n = int(SR * dur)
    t = np.arange(n, dtype=np.float64) / SR
    rng = np.random.default_rng(1606)

    # Rapid stud bite followed by tapering wet-grass & soil shear slide
    skid_env = np.minimum(1.0, t / 0.022) * np.exp(-np.maximum(0.0, t - 0.045) / 0.125)
    end_fade = np.minimum(1.0, (dur - t) / 0.045)

    # Earthy low-mid turf tear + fibrous wet-grass shear + fine grit chatter
    soil_rip = band_noise(rng, n, 260.0, 140.0, low_cut=75.0) * 0.58
    turf_body = band_noise(rng, n, 920.0, 480.0, low_cut=240.0) * 0.64
    grass_shear = band_noise(rng, n, 2850.0, 1350.0, low_cut=950.0) * 0.74
    wet_hiss = band_noise(rng, n, 5200.0, 1600.0, low_cut=2600.0) * 0.30

    # Organic uneven turf-clod grab micro-modulation (irregular friction texture)
    grit_mod = 0.72 + 0.28 * np.clip(band_noise(rng, n, 38.0, 26.0, low_cut=6.0) * 0.55, -1.0, 1.0)
    # Initial boot-edge turf plant thud (single braking bite, not rhythmic steps)
    bite_thud = np.sin(2.0 * math.pi * (92.0 + 42.0 * np.exp(-t / 0.015)) * t) * np.exp(-t / 0.028) * 0.38

    sig = ((soil_rip + turf_body + grass_shear + wet_hiss) * skid_env * grit_mod + bite_thud) * end_fade
    return bandpass_signal(sig, 70.0, 7400.0)


def pea_whistle_blast(t: np.ndarray, start_s: float, length_s: float, rng: np.random.Generator,
                      base_hz: float = 2865.0, pea_hz: float = 34.0, amp: float = 1.0) -> np.ndarray:
    dt = t - start_s
    active = (dt >= 0.0) & (dt <= length_s)
    d = np.clip(dt, 0.0, length_s)
    n = len(t)

    # Subtle pitch rise on breath attack, natural slight drop at release
    pitch_bend = -38.0 * np.exp(-d / 0.028) - 22.0 * np.exp(-np.maximum(0.0, length_s - d) / 0.04)
    pea_lfo = np.sin(2.0 * math.pi * pea_hz * d + 0.35 * np.sin(2.0 * math.pi * 5.2 * d))
    freq = base_hz + pitch_bend + 92.0 * pea_lfo + 16.0 * np.sin(2.0 * math.pi * 4.3 * d)
    phase = 2.0 * math.pi * np.cumsum(freq) / SR

    carrier = 0.64 * np.sin(phase) + 0.24 * np.sin(phase * 1.061) + 0.13 * np.sin(phase * 2.0)
    am = 0.56 + 0.44 * (0.5 + 0.5 * pea_lfo)
    breath = band_noise(rng, n, 3150.0, 950.0, low_cut=1200.0) * 0.18

    atk = np.minimum(1.0, d / 0.022)
    rel = np.minimum(1.0, (length_s - d) / 0.048)
    env = atk * rel * active
    return (carrier * am + breath) * env * amp


def make_whistle_double() -> np.ndarray:
    dur = 0.94
    n = int(SR * dur)
    t = np.arange(n, dtype=np.float64) / SR
    rng = np.random.default_rng(1707)

    # Crisp double referee blast: short-medium cadence
    sig = pea_whistle_blast(t, 0.015, 0.23, rng, base_hz=2860.0, pea_hz=34.5, amp=0.92)
    sig += pea_whistle_blast(t, 0.345, 0.42, rng, base_hz=2890.0, pea_hz=33.0, amp=1.00)
    sig = add_stadium_echo(sig, [(0.052, 0.20, 3800.0), (0.108, 0.10, 2600.0)])
    sig *= np.minimum(1.0, (dur - t) / 0.06)
    return bandpass_signal(sig, 500.0, 8200.0)


def make_whistle_full_time() -> np.ndarray:
    dur = 2.25
    n = int(SR * dur)
    t = np.arange(n, dtype=np.float64) / SR
    rng = np.random.default_rng(1808)

    # Iconic GAA full-time whistle: short - short - long authoritative blast
    sig = pea_whistle_blast(t, 0.020, 0.22, rng, base_hz=2855.0, pea_hz=34.5, amp=0.90)
    sig += pea_whistle_blast(t, 0.335, 0.23, rng, base_hz=2875.0, pea_hz=34.0, amp=0.94)
    sig += pea_whistle_blast(t, 0.680, 1.32, rng, base_hz=2895.0, pea_hz=32.5, amp=1.00)
    sig = add_stadium_echo(sig, [(0.058, 0.22, 3800.0), (0.125, 0.12, 2500.0), (0.220, 0.06, 1800.0)])
    sig *= np.minimum(1.0, (dur - t) / 0.10)
    return bandpass_signal(sig, 500.0, 8200.0)


def make_stadium_pa_chime() -> np.ndarray:
    dur = 1.55
    n = int(SR * dur)
    t = np.arange(n, dtype=np.float64) / SR
    rng = np.random.default_rng(1909)

    # Classic warm 3-note stadium Tannoy chime: C5 -> E5 -> G5
    notes = [
        (0.02, 523.25, 0.52, 0.85),
        (0.24, 659.25, 0.56, 0.92),
        (0.46, 783.99, 0.88, 1.00),
    ]
    sig = np.zeros(n, dtype=np.float64)
    for start_s, f0, decay_s, amp in notes:
        dt = t - start_s
        active = dt >= 0.0
        d = np.maximum(0.0, dt)
        # Electric chime / vibraphone bar partials with warm bell bloom
        tone = (
            1.00 * np.sin(2.0 * math.pi * f0 * d) * np.exp(-d / decay_s)
            + 0.34 * np.sin(2.0 * math.pi * (f0 * 2.0) * d + 0.2) * np.exp(-d / (decay_s * 0.48))
            + 0.14 * np.sin(2.0 * math.pi * (f0 * 3.0) * d + 0.7) * np.exp(-d / (decay_s * 0.25))
            + 0.06 * np.sin(2.0 * math.pi * (f0 * 4.02) * d) * np.exp(-d / 0.055)
        )
        atk = np.minimum(1.0, d / 0.008)
        sig += tone * atk * active * amp

    # Subtle PA horn speaker resonance & open-air stadium echo + whisper of PA carrier hiss
    pa_hiss = band_noise(rng, n, 1800.0, 900.0, low_cut=400.0) * 0.015 * np.minimum(1.0, t / 0.03) * np.minimum(1.0, (dur - t) / 0.18)
    sig = bandpass_signal(sig + pa_hiss, 280.0, 4400.0)
    sig = add_stadium_echo(sig, [(0.115, 0.30, 2600.0), (0.245, 0.17, 1750.0), (0.390, 0.09, 1300.0)])
    sig *= np.minimum(1.0, (dur - t) / 0.14)
    return sig


def main() -> None:
    parser = argparse.ArgumentParser(description="Synthesize layered AAA Ashfield match audio cues.")
    parser.add_argument("--out", type=Path, required=True, help="Output directory for 48 kHz 16-bit WAV files.")
    args = parser.parse_args()

    cues = [
        ("SW_CrowdAttackSwell.wav", make_crowd_attack_swell, 0.80),
        ("SW_CrowdNearMiss.wav", make_crowd_near_miss, 0.86),
        ("SW_CrowdGoalRoar.wav", make_crowd_goal_roar, 0.88),
        ("SW_HurleyHook.wav", make_hurley_hook, 0.90),
        ("SW_HandPass.wav", make_hand_pass, 0.90),
        ("SW_TurfSkid.wav", make_turf_skid, 0.84),
        ("SW_WhistleDouble.wav", make_whistle_double, 0.86),
        ("SW_WhistleFullTime.wav", make_whistle_full_time, 0.86),
        ("SW_StadiumPAChime.wav", make_stadium_pa_chime, 0.82),
    ]
    for filename, builder, peak in cues:
        write_wav(args.out / filename, builder(), peak_target=peak)
    print(f"Synthesized {len(cues)} AAA audio cues in {args.out}")


if __name__ == "__main__":
    main()
