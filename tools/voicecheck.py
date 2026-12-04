"""Measure, compare, A/B and tune drum voices against recordings of the original (Def Box 55 / 110 tools, merged).

Usage (from the repo root; numpy and scipy needed, so run with python -P, not -I):
    python -P tools/voicecheck.py compare [renders_dir]           ours vs the original, one row per voice
    python -P tools/voicecheck.py bands [renders_dir] [voice ...]  1/3-octave difference + attack click
    python -P tools/voicecheck.py ab voice [voice ...]             build/ab/<voice>_ab.wav: original, ours, x3
    python -P tools/voicecheck.py tune voice [--maxiter N] [--popsize N]
    python -P tools/voicecheck.py gateclick voice [voice ...]   what the trigger's falling edge adds (needs "render")
    python -P tools/voicecheck.py selftest
  Preset machines (patterns as the reference; see references/preset-machines.md), no config needed:
    python -P tools/voicecheck.py hits recording.wav out_dir [--bpm B] [--steps-per-beat 4]
                                                                  cut a pattern into hit_NNN.wav, one row each
    python -P tools/voicecheck.py pairs original_hits_dir our_hits_dir   hit-by-hit table of the same rhythm
    python -P tools/voicecheck.py abpair original.wav ours.wav out.wav   pattern A/B, original then ours, x3
Options: --config PATH (default tools/voices.json). renders_dir defaults to the config's "renders".

tools/voices.json (paths relative to the repo root; "render" and "tunable" only needed for tune):
{
  "ref_dir": "../reference/DR-110/samples_ref",
  "renders": "build/renders",
  "render": "build/Release/voicesim {voice} {seconds} {out}",
  "voices": {
    "bd": {"ref": "DR110KIK.WAV", "band": [40, 200], "pitched": true, "seconds": 0.5},
    "cp": {"ref": "DR110CLP.WAV", "band": [500, 2000], "bursts": true}
  },
  "tunable": {"bd": [["bd.Q10", 150, 600], ["bd.C44", 19.8e-9, 24.2e-9]]}
}
"band" is where the voice's tonal peak is searched. "pitched" adds the pitch to the tuning loss (pin it, or
the optimiser cheats on it) and takes the loss's decay from the band-passed decays (bp20/bp40: the 5 ms RMS of the
signal through a half-octave-each-side band-pass around its own peak, so the recording's hum and whines, far outside
that band, don't lengthen the target). "bursts" adds the 30 ms burst envelope (multi-pulse voices like a clap).
"body": true (the metals) takes the loss's decay from body_measure instead: the body's -20 dB time and the strike
over the body, both on the signal high-passed at 1 kHz with the excluded bands filtered out, so the recordings' hum
and whines don't lengthen them. compare prints them and the share of energy above 16 kHz for every voice, and
"loud": BS.1770 momentary loudness against the sample peak (loud_db), what a peak-matched A/B hears. "win_ms" (the
metals): the body window of strike_body; compare then prints the RMS of ours - ref over the strike's and the body's
1/3 octaves from 1 to 16 kHz, and every voice's strike_tilt (the click); bands prints them band by band.
"noise_body": true (the SNARE, pitched with a noise part) adds body_measure's terms to the pitched loss, and bands
prints its tone against its noise over the strike and the body (tone_noise). "peak_ms": the pitch from the first
peak_ms only (a short tone under a long tail). "exclude": [[lo, hi], ...] Hz bands left out of the spectral measures (1/3-octave levels and band distance,
centroid) and, through time-domain band-stops, of the loss's band envelopes, in the reference and in our render
(mains hum and whines the real unit's recording carries). The FFT of the signal is never zeroed: decays, attack,
onset-to-peak and pitch see it whole. "background": true subtracts the power spectrum of the
50 ms of source recording before the reference hit (hit found through ref_dir/index.csv's time_s, source
ref_dir/../audio/for_sale_480p.wav) from the hit's.
"render" is run with name=value part overrides appended and must write a WAV at 44.1 kHz.
References and renders are 44.1 kHz WAVs; renders should be saved at full scale.
"""
import json
import os
import subprocess
import sys
import tempfile

import numpy as np
from scipy.io import wavfile
from scipy.signal import butter, lfilter, resample_poly, sosfilt

SR = 44100
PEAK = 10 ** (-1 / 20)
SOURCE = "for_sale_480p.wav"   # under ref_dir/../audio/: the recording the solo hits were cut from


# ---------- config ----------

def load_config(path):
    with open(path, encoding="utf-8") as f:
        cfg = json.load(f)
    cfg.setdefault("renders", "build/renders")
    cfg["ref_dir"] = os.environ.get("DEFBOX_REF", cfg.get("ref_dir", ""))
    return cfg


def voice_cfg(cfg, name):
    if name not in cfg["voices"]:
        sys.exit(f"unknown voice {name}; the config has {', '.join(cfg['voices'])}")
    v = dict(cfg["voices"][name])
    v["path"] = os.path.join(cfg["ref_dir"], v["ref"])
    return v


# ---------- reference clean-up: background ----------

WHINE = [[3300, 3550], [6650, 6950]]  # Hz: the real unit's whines, the only bins the background is taken from


def subtract_background(x, bg):
    """Spectral subtraction inside the WHINE bands only: bg's power spectrum (Hann window, scaled so a steady tone
    reads the same height as in x's unwindowed FFT) off x's, x's phase kept; every other bin is left alone (the
    tone scaling would over-subtract broadband noise by ~11 dB)."""
    n = 1 << int(np.ceil(np.log2(len(x))))
    w = np.hanning(len(bg))
    X, f = np.fft.rfft(x, n), np.fft.rfftfreq(n, 1 / SR)
    pb = np.abs(np.fft.rfft(bg * w, n)) ** 2 * (len(x) / w.sum()) ** 2
    p = np.abs(X) ** 2
    gain = np.sqrt(np.maximum(p - pb, 0) / (p + 1e-30))
    inband = np.zeros(len(f), bool)
    for lo, hi in WHINE:
        inband |= (f >= lo) & (f <= hi)
    return np.fft.irfft(X * np.where(inband, gain, 1.0), n)[: len(x)]


def prepare(x, v, bg=None):
    """What gets measured: the config's background subtracted (if bg is given). Excluded bands are not touched here:
    measure() leaves them out of the spectral measures only."""
    if v.get("background") and bg is not None:
        x = subtract_background(x, bg)
    return x


def background_window(cfg, v, hit):
    """The 50 ms of source recording ending 1 ms before the reference hit's onset (its time_s in index.csv)."""
    import csv
    with open(os.path.join(cfg["ref_dir"], "index.csv"), newline="") as f:
        t = next((float(r["time_s"]) for r in csv.DictReader(f) if r["file"].replace("\\", "/") == v["ref"]), None)
    if t is None:
        sys.exit(f"background: {v['ref']} is not in {cfg['ref_dir']}/index.csv")
    src = read(os.path.join(cfg["ref_dir"], "..", "audio", SOURCE), resample=True)
    src = src / np.abs(src).max()  # the hit files are cut from the recording normalised to its peak
    end = int(round(t * SR)) - MS  # the hit file starts 1 ms before its onset
    if end - 50 * MS < 0:
        sys.exit(f"background: {v['ref']} starts at {t} s, under 50 ms into the recording")
    bg = src[end - 50 * MS:end]
    rms = lambda y: float(np.sqrt(np.mean(y * y)))  # noqa: E731
    if rms(bg) >= rms(hit):
        print(f"WARNING: background of {v['ref']} (rms {rms(bg):.4g}) is not below the hit's ({rms(hit):.4g})",
              file=sys.stderr)
    return bg


def load_ref(cfg, v):
    """The reference hit, cleaned up as its config says."""
    x = read(v["path"])
    return prepare(x, v, background_window(cfg, v, x) if v.get("background") else None)


def load_ours(path, v):
    return prepare(read(path), dict(v, background=False))


# ---------- measurement (compare.py) ----------

def read(path, resample=False):
    sr, x = wavfile.read(path)
    x = x.astype(np.float64)
    x = x.mean(axis=1) if x.ndim > 1 else x
    if sr != SR:
        if not resample:
            sys.exit(f"{path}: {sr} Hz, expected {SR}")
        from math import gcd
        from scipy.signal import resample_poly
        g = gcd(SR, sr)
        x = resample_poly(x, SR // g, sr // g)
    return x


def from_onset(x):
    """Normalised, starting at the first sample above 5% of the peak."""
    x = x / (np.max(np.abs(x)) or 1.0)
    return x[int(np.argmax(np.abs(x) > 0.05)):]


def decay_ms(x, db):
    above = np.nonzero(np.abs(x) > 10 ** (db / 20))[0]
    return 1000.0 * above[-1] / SR if len(above) else 0.0


def trailing_rms(x, ms):
    n = max(1, int(ms * 1e-3 * SR))
    c = np.concatenate([[0.0], np.cumsum(x * x)])
    i = np.arange(len(x))
    return np.sqrt(np.maximum(0.0, c[i + 1] - c[np.maximum(0, i + 1 - n)]) / n)


def smoothed_decay_ms(x, db=-20.0):
    """Last point a 5 ms RMS is above db of its maximum (robust on noisy voices, unlike decay_ms)."""
    e = trailing_rms(x, 5)
    above = np.nonzero(e > e.max() * 10 ** (db / 20))[0]
    return 1000.0 * above[-1] / SR if len(above) else 0.0


def onset_to_peak_ms(x):
    return 1000.0 * int(np.argmax(trailing_rms(x[: int(0.05 * SR)], 1))) / SR


CENTRES = 1000.0 * 2.0 ** (np.arange(-14, 13) / 3.0)
CENTRES = CENTRES[(CENTRES >= 50) & (CENTRES <= 16000)]


def stop_bands(x, exclude, above=0.0):
    """x with each excluded band from `above` Hz up taken out by a filter: a 2nd-order Butterworth band-stop, or a
    4th-order low-pass at lo for a band reaching Nyquist (the recordings' codec cut-off)."""
    for lo, hi in exclude or []:
        if lo < above:
            continue
        sos = butter(4, lo, "low", fs=SR, output="sos") if hi >= SR / 2 else butter(2, [lo, hi], "bandstop", fs=SR, output="sos")
        x = sosfilt(sos, x)
    return x


def hi_share(x, hz):
    """Percent of x's energy above hz (unwindowed: Parseval's split of the whole signal)."""
    p = np.abs(np.fft.rfft(x)) ** 2
    return float(100 * np.sum(p[np.fft.rfftfreq(len(x), 1 / SR) > hz]) / (np.sum(p) + 1e-30))


BODY_HP = butter(4, 1000, "high", fs=SR, output="sos")


def body_measure(x, exclude=None):
    """A noise voice's strike and body (the metals), robust to the recordings' hum and whines: x (normalised, from
    its onset) high-passed at 1 kHz, the excluded bands above 1 kHz filtered out, then a 5 ms RMS. The body is that
    RMS's median over 10-30 ms. Returns (click: the first 8 ms' peak over the body, dB; body20: the last time the RMS
    is above body - 20 dB, ms; the last 8 ms of x left out, where a cut hit holds its next hit's onset)."""
    e = trailing_rms(stop_bands(sosfilt(BODY_HP, x), exclude, 1000), 5)
    e = e[: max(len(e) - 8 * MS, 31 * MS)]
    b = float(np.median(e[10 * MS:30 * MS])) + 1e-20
    above = np.nonzero(e > 0.1 * b)[0]
    return 20 * np.log10(e[: 8 * MS].max() / b + 1e-20), 1000.0 * above[-1] / SR if len(above) else 0.0


# ITU-R BS.1770-4's K-weighting (its pre-filter and RLB high-pass), as the standard gives them: at 48 kHz.
KW48 = (([1.53512485958697, -2.69169618940638, 1.19839281085285], [1.0, -1.69065929318241, 0.73248077421585]),
        ([1.0, -2.0, 1.0], [1.0, -1.99004745483398, 0.99007225036621]))


def loud_db(x):
    """Loudness against the peak (dB, LUFS - dBFS): x resampled to 48 kHz for the standard's coefficients, K-weighted,
    its largest 400 ms mean square (BS.1770 momentary loudness; zeros past the end, so a short hit is averaged over
    400 ms too) over x's sample peak. A full-scale 997 Hz sine reads -3.0. A spike that sets the peak, or a body that's
    low against it, reads lower: what a peak-matched A/B hears as quiet."""
    y = resample_poly(np.concatenate([x, np.zeros(SR // 2)]), 160, 147)
    for b, a in KW48:
        y = lfilter(b, a, y)
    n = 400 * 48
    c = np.concatenate([[0.0], np.cumsum(y * y)])
    ms = float(((c[n:] - c[:-n]) / n).max())
    return -0.691 + 10 * np.log10(ms + 1e-30) - 20 * np.log10(np.abs(x).max() + 1e-30)


SB_CENTRES = CENTRES[(CENTRES >= 1000) & (CENTRES <= 16000)]


def sb_bands(x, a_ms, b_ms, exclude=None):
    """Energy per 1/3 octave from 1 to 16 kHz (the top band cut at 16 kHz), then 16-20 kHz, of x from a_ms to b_ms
    (x normalised, from its onset), dB re the sample peak: the levels a peak-matched A/B hears. Excluded bins between
    1 and 16 kHz (the whines) take their band's mean, so a band keeps its width."""
    x = x / (np.abs(x).max() or 1.0)
    y = x[int(a_ms * MS):int(b_ms * MS)]
    p = np.abs(np.fft.rfft(y)) ** 2 / max(len(y), 1)
    f = np.fft.rfftfreq(len(y), 1 / SR)
    for lo, hi in exclude or []:
        if lo > 1000 and hi < 16000:
            p[(f >= lo) & (f <= hi)] = np.nan
    edges = [(c / 2 ** (1 / 6), min(c * 2 ** (1 / 6), 16000)) for c in SB_CENTRES] + [(16000, 20000)]
    out = []
    for lo, hi in edges:
        k = (f >= lo) & (f < hi)
        out.append(10 * np.log10(np.nanmean(p[k]) * k.sum() + 1e-30) if k.any() else -300.0)
    return np.array(out)


def strike_body(x, win_ms, exclude=None):
    """sb_bands over the strike (0-8 ms) and the body (10 ms to win_ms). Ours minus the recording's, band by band, is
    the metals' spectral guide (round 5): body_measure's levels are broadband, measure()'s bands are one spectrum of
    the whole file, where a reference's background after the hit fills the low bands."""
    return sb_bands(x, 0, 8, exclude), sb_bands(x, 10, win_ms, exclude)


def strike_tilt(x):
    """The click (round 5): the first 2 ms's energy in 0.4-2.5 kHz over 4-12 kHz, dB (x from its onset). A metal's
    strike is its tank rung by the VCA switching on; with no in-band resonance the switch-on reaches the output as a
    bare L*dI/dt pulse, low and mid, which the ear hears as a click. Ours minus the recording's over about +2 dB."""
    y = x[:2 * MS]
    p = np.abs(np.fft.rfft(y, 8192)) ** 2
    f = np.fft.rfftfreq(8192, 1 / SR)
    return float(10 * np.log10((p[(f >= 400) & (f < 2500)].sum() + 1e-30) / (p[(f >= 4000) & (f < 12000)].sum() + 1e-30)))


def measure(x, band, exclude=None, peak_ms=None):
    """x: normalised, starting at onset. exclude: [[lo, hi], ...] Hz left out of the band levels and the centroid
    (their bins zeroed in the spectrum); the peak (pitch) and the time-domain measures use everything. peak_ms: the
    peak from the first peak_ms only (a short tone under a long tail: the whole file's Hann window all but hides it)."""
    n = 1 << 16
    mag = np.abs(np.fft.rfft(x * np.hanning(len(x)), n))
    freqs = np.fft.rfftfreq(n, 1 / SR)
    in_band = (freqs >= band[0]) & (freqs <= band[1])
    head = x[:int(peak_ms * MS)] if peak_ms else x
    pmag = np.abs(np.fft.rfft(head * np.hanning(len(head)), n)) if peak_ms else mag
    spec = mag.copy()
    for lo, hi in exclude or []:
        spec[(freqs >= lo) & (freqs <= hi)] = 0
    levels = np.array([10 * np.log10(np.sum(spec[(freqs >= c / 2 ** (1 / 6)) & (freqs < c * 2 ** (1 / 6))] ** 2) + 1e-20)
                       for c in CENTRES])
    peak = freqs[in_band][np.argmax(pmag[in_band])]
    bp = sosfilt(butter(2, [peak / 2 ** 0.5, min(peak * 2 ** 0.5, 0.45 * SR)], "band", fs=SR, output="sos"), x)
    click, body20 = body_measure(x, exclude)
    return {
        "click": click, "body20": body20,
        "hi16": hi_share(x, 16000), "loud": loud_db(x), "tilt": strike_tilt(x),
        "peak": peak,
        "centroid": float(np.sum(freqs * spec) / np.sum(spec)),
        "d20": decay_ms(x, -20), "d40": decay_ms(x, -40),
        "sd20": smoothed_decay_ms(x), "tpk": onset_to_peak_ms(x),
        "bp20": smoothed_decay_ms(bp), "bp40": smoothed_decay_ms(bp, -40),
        "bands": levels - levels.max(),
    }


def tone_noise(x, peak, exclude=None):
    """A pitched voice with a noise part (the SNARE): its tone (x band-passed half an octave each side of peak, as
    measure's bp) and its noise (body_measure's signal: high-passed at 1 kHz, excluded bands out), each an RMS in dB re
    x's peak, over the strike (0-8 ms) and the body (10-40 ms). Returns (tone strike, noise strike, tone body, noise
    body)."""
    x = x / (np.abs(x).max() or 1.0)
    tone = sosfilt(butter(2, [peak / 2 ** 0.5, min(peak * 2 ** 0.5, 0.45 * SR)], "band", fs=SR, output="sos"), x)
    noise = stop_bands(sosfilt(BODY_HP, x), exclude, 1000)
    r = lambda y, a, b: 20 * np.log10(np.sqrt(np.mean(y[a * MS:b * MS] ** 2)) + 1e-12)  # noqa: E731
    return r(tone, 0, 8), r(noise, 0, 8), r(tone, 10, 40), r(noise, 10, 40)


def band_dist(a, b):
    return float(np.sqrt(np.mean((np.maximum(a["bands"], -60) - np.maximum(b["bands"], -60)) ** 2)))


def click_db(x):
    """Energy above 2 kHz in the first 5 ms after onset, relative to the first 50 ms (dB)."""
    hp = sosfilt(butter(4, 2000, "high", fs=SR, output="sos"), x)
    a = np.sum(hp[: int(0.005 * SR)] ** 2)
    return 10 * np.log10(a / (np.sum(x[: int(0.05 * SR)] ** 2) + 1e-20) + 1e-20)


# ---------- the tuning loss (voicefit.py / tune.py) ----------

TBANDS = [butter(4, 150, "low", fs=SR, output="sos"), butter(4, [150, 400], "band", fs=SR, output="sos"),
          butter(4, [400, 1000], "band", fs=SR, output="sos"), butter(4, [1000, 4000], "band", fs=SR, output="sos"),
          butter(4, [4000, 9000], "band", fs=SR, output="sos"), butter(4, 9000, "high", fs=SR, output="sos")]
TWIN = [(0, 5), (5, 10), (10, 20), (20, 40), (40, 80)]
HP20 = butter(2, 20, "high", fs=SR, output="sos")
MS = SR // 1000


def to16(x):
    """Normalise and quantise like a 16-bit WAV render, so tuning sees what compare sees."""
    return np.round(np.clip(x / (np.max(np.abs(x)) + 1e-12), -1, 1) * 32767) / 32767


def db(v):
    return max(-60.0, 20 * np.log10(v + 1e-9))


def band_env(x, exclude=None):
    """Band levels over the first 80 ms in five windows, plus a 5 ms broadband RMS over 150 ms. exclude: each band
    taken out first by a filter (stop_bands; not FFT zeroing, which would also change the waveform's time-domain measures)."""
    o = int(np.argmax(np.abs(x) > 0.05))
    x = stop_bands(sosfilt(HP20, x[max(0, o - 20):]), exclude)
    n = 5 * MS
    out = [db(np.sqrt(np.mean(x[i:i + n] ** 2))) for i in range(0, int(0.15 * SR), n)]
    for sos in TBANDS:
        y = sosfilt(sos, x)
        out += [db(np.sqrt(np.mean(y[int(a * SR / 1000):int(b * SR / 1000)] ** 2))) for a, b in TWIN]
    return np.array(out)


def ms_env(x, ms):
    """1 ms broadband RMS over the first `ms` ms (16: the attack; 31: a clap's bursts)."""
    o = int(np.argmax(np.abs(x) > 0.05))
    x = x[max(0, o - MS):]
    return np.array([db(np.sqrt(np.mean(x[i:i + MS] ** 2))) for i in range(0, MS * ms, MS)])


def features(x, v):
    x = to16(x)
    f = {"m": measure(x[int(np.argmax(np.abs(x) > 0.05)):], v["band"], v.get("exclude"), v.get("peak_ms")),
         "env": band_env(x, v.get("exclude")), "atk": ms_env(x, 16)}
    if v.get("bursts"):
        f["burst"] = ms_env(x, 31)
    return f


def loss(f, r, v):
    """Spectrum, decay, centroid, (pitch), band envelopes, attack shape, onset-to-peak, (bursts).
    Every term is added with +=: one '=' once silently dropped the time terms for two rounds."""
    m, rm = f["m"], r["m"]
    total = band_dist(m, rm)
    if v.get("body") or v.get("noise_body"):  # a metal, or the SNARE's noise part: body_measure's length and strike
        total += 10 * abs(m["body20"] - rm["body20"]) / rm["body20"] + 0.5 * abs(m["click"] - rm["click"])
    if not v.get("body"):
        d20, d40 = ("bp20", "bp40") if v.get("pitched") else ("sd20", "d40")
        total += 10 * (abs(m[d20] - rm[d20]) / rm[d20] + 0.5 * abs(m[d40] - rm[d40]) / rm[d40])
    total += 10 * abs(m["centroid"] - rm["centroid"]) / rm["centroid"]
    if v.get("pitched"):
        total += 40 * abs(m["peak"] - rm["peak"]) / rm["peak"]
    total += 1.5 * np.sqrt(np.mean((f["env"] - r["env"]) ** 2))
    total += 1.5 * np.sqrt(np.mean((f["atk"] - r["atk"]) ** 2))
    total += 3.0 * abs(m["tpk"] - rm["tpk"])
    if v.get("bursts"):
        total += 1.5 * np.sqrt(np.mean((f["burst"] - r["burst"]) ** 2))
    return float(total)


# ---------- commands ----------

def cmd_compare(cfg, args):
    renders = args[0] if args else cfg["renders"]
    print(f"{'voice':5} {'peak Hz':>15} {'centroid Hz':>15} {'-20dB ms':>13} {'-40dB ms':>13} "
          f"{'smooth-20 ms':>13} {'bp-20 ms':>13} {'bp-40 ms':>13} {'onset-pk ms':>11} {'band dist dB':>12} "
          f"{'body-20 ms':>13} {'click dB':>11} {'>16 kHz %':>11} {'loud dB':>13} {'tilt dB':>13} {'strk/body':>9}")
    print(f"{'':5} {'ours / ref':>15} {'ours / ref':>15}" + f" {'ours / ref':>13}" * 5 + f" {'ours / ref':>11} {'':>12}"
          f" {'ours / ref':>13} {'ours / ref':>11} {'ours / ref':>11} {'ours / ref':>13} {'ours / ref':>13} {'dB rms':>9}")
    for name in cfg["voices"]:
        v, path = voice_cfg(cfg, name), os.path.join(renders, f"{name}.wav")
        if not os.path.exists(path):
            print(f"{name:5} (no render yet)")
            continue
        ex = v.get("exclude")
        xo, xr = from_onset(load_ours(path, v)), from_onset(load_ref(cfg, v))
        o, r = measure(xo, v["band"], ex, v.get("peak_ms")), measure(xr, v["band"], ex, v.get("peak_ms"))
        sb = "-"
        if v.get("win_ms"):  # the metals: ours - ref per band, RMS over 1-16 kHz, strike / body
            d = [a - b for a, b in zip(strike_body(xo, v["win_ms"], ex), strike_body(xr, v["win_ms"], ex))]
            sb = f"{np.sqrt(np.mean(d[0][:-1] ** 2)):.1f}/{np.sqrt(np.mean(d[1][:-1] ** 2)):.1f}"
        print(f"{name:5} {o['peak']:7.0f}/{r['peak']:<7.0f} {o['centroid']:7.0f}/{r['centroid']:<7.0f} "
              f"{o['d20']:6.1f}/{r['d20']:<6.1f} {o['d40']:6.1f}/{r['d40']:<6.1f} "
              f"{o['sd20']:6.1f}/{r['sd20']:<6.1f} {o['bp20']:6.1f}/{r['bp20']:<6.1f} {o['bp40']:6.1f}/{r['bp40']:<6.1f} "
              f"{o['tpk']:5.1f}/{r['tpk']:<5.1f} {band_dist(o, r):12.1f} {o['body20']:6.1f}/{r['body20']:<6.1f} "
              f"{o['click']:5.1f}/{r['click']:<5.1f} {o['hi16']:5.1f}/{r['hi16']:<5.2f} {o['loud']:6.1f}/{r['loud']:<6.1f} "
              f"{o['tilt']:6.1f}/{r['tilt']:<6.1f} {sb:>9}")


def cmd_bands(cfg, args):
    renders = args[0] if args else cfg["renders"]
    print("band Hz  " + " ".join(f"{c:>6.0f}" for c in CENTRES))
    for name in args[1:] or list(cfg["voices"]):
        v = voice_cfg(cfg, name)
        ours, ref = from_onset(load_ours(os.path.join(renders, f"{name}.wav"), v)), from_onset(load_ref(cfg, v))
        mo, mr = (measure(y, v["band"], v.get("exclude"), v.get("peak_ms")) for y in (ours, ref))
        print(f"{name:8s} " + " ".join(f"{x:+6.1f}" for x in mo["bands"] - mr["bands"]) +
              f"   click {click_db(ours):+.1f} / {click_db(ref):+.1f} dB")
        if v.get("noise_body"):
            to, tr = tone_noise(ours, mo["peak"], v.get("exclude")), tone_noise(ref, mr["peak"], v.get("exclude"))
            print(f"{'':8s} tone / noise, dB re the peak, ours | ref: strike (0-8 ms) {to[0]:.1f} / {to[1]:.1f} | "
                  f"{tr[0]:.1f} / {tr[1]:.1f}; body (10-40 ms) {to[2]:.1f} / {to[3]:.1f} | {tr[2]:.1f} / {tr[3]:.1f}")
    metals = [n for n in args[1:] or list(cfg["voices"]) if voice_cfg(cfg, n).get("win_ms")]
    if metals:
        print("strike (0-8 ms) and body (10 ms - win_ms), ours - ref, dB per band re the peak:")
        print("band kHz        " + " ".join(f"{c / 1000:>6.3g}" for c in SB_CENTRES) + "  16-20")
    for name in metals:
        v = voice_cfg(cfg, name)
        ours, ref = from_onset(load_ours(os.path.join(renders, f"{name}.wav"), v)), from_onset(load_ref(cfg, v))
        for part, a, b in zip(("strike", "body"), strike_body(ours, v["win_ms"], v.get("exclude")),
                              strike_body(ref, v["win_ms"], v.get("exclude"))):
            print(f"{name:8s} {part:6s} " + " ".join(f"{x:+6.1f}" for x in a - b))
        print(f"{name:8s} tilt   {strike_tilt(ours) - strike_tilt(ref):+.1f} dB (ours - ref; a click over about +2)")


def write_ab(orig_path, ours_path, out_path):
    """Original, 0.5 s gap, ours, 0.5 s gap, three times; each starts 1 ms before its onset, peak -1 dBFS."""
    def prep(path):
        x = read(path, resample=True)
        o = max(0, int(np.argmax(np.abs(x) > 0.05 * np.abs(x).max())) - MS)
        return PEAK * x[o:] / np.abs(x[o:]).max()

    gap = np.zeros(SR // 2)
    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    x = np.concatenate([prep(orig_path), gap, prep(ours_path), gap] * 3)
    wavfile.write(out_path, SR, np.round(np.clip(x, -1, 1) * 32767).astype(np.int16))
    print("wrote", os.path.abspath(out_path))


def cmd_ab(cfg, args):
    if not args:
        sys.exit("ab: name at least one voice")
    out_dir = os.path.join(os.path.dirname(os.path.normpath(cfg["renders"])) or ".", "ab")
    for name in args:
        write_ab(voice_cfg(cfg, name)["path"], os.path.join(cfg["renders"], f"{name}.wav"),
                 os.path.join(out_dir, f"{name}_ab.wav"))


def cmd_abpair(_cfg, args):
    if len(args) != 3:
        sys.exit("abpair: <original.wav> <ours.wav> <out.wav>")
    write_ab(*args)


# ---------- preset machines: hits cut out of pattern recordings (references/preset-machines.md) ----------

HP2K = butter(4, 2000, "high", fs=SR, output="sos")


def find_onsets(x, rise_db=6.0, floor_db=-45.0, min_gap_ms=30):
    """Onset samples: a 1 ms frame at least rise_db over the loudest of the 20 ms before it (a full cycle of a
    50 Hz kick, whose 1 ms level ripples with its waveform), broadband or above 2 kHz (so a hat over a ringing kick
    still counts), within floor_db of the loudest frame."""
    n = len(x) // MS
    onsets, last = [], -min_gap_ms
    levels = []
    for y in (x, sosfilt(HP2K, x)):
        f = y[: n * MS].reshape(n, MS)
        lv = 20 * np.log10(np.sqrt(np.mean(f * f, axis=1)) + 1e-12)
        levels.append((lv, lv.max() + floor_db))
    for k in range(n):
        hit = any(lv[k] > floor and lv[k] - lv[max(0, k - 20):k].max(initial=-240.0) >= rise_db for lv, floor in levels)
        if hit and k - last >= min_gap_ms:
            onsets.append(k * MS)
            last = k
    return onsets


def cmd_hits(_cfg, args):
    opt = {"bpm": None, "steps-per-beat": 4}
    pos = []
    i = 0
    while i < len(args):
        if args[i].startswith("--"):
            opt[args[i][2:]] = float(args[i + 1])
            i += 2
        else:
            pos.append(args[i])
            i += 1
    if len(pos) != 2:
        sys.exit("hits: <recording.wav> <out_dir> [--bpm B] [--steps-per-beat 4]")
    x = read(pos[0], resample=True)
    x = x / (np.max(np.abs(x)) or 1.0)  # levels below are relative to the recording's peak
    onsets = find_onsets(x)
    starts = [max(0, o - MS) for o in onsets] + [len(x)]
    os.makedirs(pos[1], exist_ok=True)
    step_s = 60.0 / opt["bpm"] / opt["steps-per-beat"] if opt["bpm"] else None
    print(f"{'hit':>4} {'time s':>8} {'step':>6} {'gap ms':>7} {'peak dB':>8} {'centroid':>9} {'<200Hz':>7} {'>5kHz':>6}  tail")
    for i, (a, b) in enumerate(zip(starts, starts[1:])):
        seg = x[a:b]
        wavfile.write(os.path.join(pos[1], f"hit_{i:03d}.wav"), SR, seg.astype(np.float32))
        mag2 = np.abs(np.fft.rfft(seg)) ** 2
        freqs = np.fft.rfftfreq(len(seg), 1 / SR)
        total = mag2.sum() + 1e-20
        e = trailing_rms(seg, 5)
        clean = e[int(np.argmax(e)):].min() < e.max() * 0.01  # reached -40 dB before the next onset
        step = f"{(onsets[i] - onsets[0]) / SR / step_s:6.2f}" if step_s else f"{'':>6}"
        print(f"{i:4d} {onsets[i] / SR:8.3f} {step} {1000 * (b - a) / SR:7.0f} {20 * np.log10(np.abs(seg).max() + 1e-12):8.1f} "
              f"{np.sum(freqs * mag2) / total:9.0f} {100 * mag2[freqs < 200].sum() / total:6.0f}% "
              f"{100 * mag2[freqs > 5000].sum() / total:5.0f}%  {'clean' if clean else 'cut'}")
    print(f"{len(onsets)} hits written to {os.path.abspath(pos[1])}")


def cmd_pairs(_cfg, args):
    """Hit-by-hit table, ours vs the original, from two `hits` folders of the same rhythm."""
    if len(args) != 2:
        sys.exit("pairs: <original_hits_dir> <our_hits_dir>")
    names = [sorted(f for f in os.listdir(d) if f.startswith("hit_") and f.endswith(".wav")) for d in args]
    if len(names[0]) != len(names[1]):
        print(f"WARNING: {len(names[0])} hits in the original, {len(names[1])} in ours: rows after the first "
              "missed or extra onset don't line up")
    print(f"{'hit':>4} {'level dB':>13} {'centroid Hz':>15} {'smooth-20 ms':>13} {'onset-pk ms':>11} {'band dist dB':>12}")
    print(f"{'':>4} {'ref / ours':>13} {'ref / ours':>15} {'ref / ours':>13} {'ref / ours':>11}")
    for i, (fr, fo) in enumerate(zip(*names)):
        xr, xo = read(os.path.join(args[0], fr)), read(os.path.join(args[1], fo))
        r, o = measure(from_onset(xr), (40, 16000)), measure(from_onset(xo), (40, 16000))
        lr, lo = (20 * np.log10(np.abs(v).max() + 1e-12) for v in (xr, xo))
        print(f"{i:4d} {lr:6.1f}/{lo:<6.1f} {r['centroid']:7.0f}/{o['centroid']:<7.0f} {r['sd20']:6.1f}/{o['sd20']:<6.1f} "
              f"{r['tpk']:5.1f}/{o['tpk']:<5.1f} {band_dist(o, r):12.1f}")


def render(cfg, voice, parts, extra=()):
    v = voice_cfg(cfg, voice)
    with tempfile.TemporaryDirectory() as d:
        out = os.path.join(d, "x.wav")
        cmd = cfg["render"].format(voice=voice, seconds=v.get("seconds", 1.0), out=out).split()
        cmd[0] = os.path.normpath(cmd[0])  # Windows won't start "build/Release/x.exe" with forward slashes
        r = subprocess.run(cmd + [f"{k}={val:.6g}" for k, val in parts.items()] + list(extra), capture_output=True, text=True)
        if r.returncode != 0:
            raise RuntimeError(r.stderr.strip())
        return load_ours(out, v)


def gate_click(a, b):
    """What the trigger's falling edge adds (round 5): a is the hit with its normal gate, b the same hit with the gate
    held long, both normalised the same way (the strike, before the gate ends, sets both peaks). Returns the difference's
    5 ms RMS over a's 5 ms RMS there (dB) and where (ms from a's onset). A physical gate end moves a metal's body
    little; a solver artefact (backward Euler damping a tank that rings near Nyquist) reads -15 dB or more."""
    n = min(len(a), len(b))
    d = a[:n] - b[:n]
    o = int(np.argmax(np.abs(a) > 0.05 * np.abs(a).max()))
    if not np.any(d):
        return -300.0, 0.0
    i = int(np.argmax(np.abs(d)))
    w = slice(max(0, i - 2 * MS), i + 3 * MS)
    return (20 * np.log10(np.sqrt(np.mean(d[w] ** 2)) / (np.sqrt(np.mean(a[w] ** 2)) + 1e-30) + 1e-30),
            1000.0 * (i - o) / SR)


def cmd_gateclick(cfg, args):
    """voicecheck gateclick voice [voice ...]: renders each twice (its gate, then --gate-ms 1000) and prints gate_click."""
    for name in args:
        lvl, at = gate_click(render(cfg, name, {}), render(cfg, name, {}, ["--gate-ms", "1000"]))
        print(f"{name:10s} the gate's end adds {lvl:+6.1f} dB re the hit, at {at:6.1f} ms")


def cmd_tune(cfg, args):
    from scipy.optimize import differential_evolution
    if not args:
        sys.exit("tune: name a voice")
    voice, opt = args[0], {"maxiter": 30, "popsize": 6}
    for i in range(1, len(args) - 1, 2):
        opt[args[i].lstrip("-")] = int(args[i + 1])
    spec = cfg.get("tunable", {}).get(voice)
    if not spec or "render" not in cfg:
        sys.exit(f"tune needs \"render\" and \"tunable\".{voice} in the config (parts within tolerance only)")
    v = voice_cfg(cfg, voice)
    r = features(load_ref(cfg, v), v)
    lo, hi = np.array([s[1] for s in spec], float), np.array([s[2] for s in spec], float)

    def parts(z):
        return {s[0]: float(val) for s, val in zip(spec, lo + z * (hi - lo))}

    start = loss(features(render(cfg, voice, parts(np.full(len(spec), 0.5))), v), r, v)  # fails loudly on a bad setup
    print(f"{voice}: loss at the middle of every range {start:.3f}")

    def obj(z):
        try:
            val = loss(features(render(cfg, voice, parts(z)), v), r, v)
        except Exception:
            return 1e9
        return val if np.isfinite(val) else 1e9

    best = differential_evolution(obj, [(0, 1)] * len(spec), maxiter=opt["maxiter"], popsize=opt["popsize"],
                                  seed=0, tol=1e-4, polish=False)
    print(f"{voice}: loss {best.fun:.3f}  (write each value back with its drawn value in a comment)")
    for name, val in parts(best.x).items():
        print(f"   {name} = {val:.5g}")


def cmd_selftest(_cfg, _args):
    t = np.arange(int(0.5 * SR)) / SR
    hit = lambda f, tau: np.sin(2 * np.pi * f * t) * np.exp(-t / tau)  # noqa: E731
    v = {"band": [40, 200], "pitched": True, "bursts": True}
    a, b = hit(55, 0.05), hit(80, 0.15)
    m = measure(from_onset(a), v["band"])
    assert abs(m["peak"] - 55) < 2, m["peak"]
    assert 100 < m["sd20"] < 140, m["sd20"]  # -20 dB of a 50 ms exponential is ~115 ms
    ra = features(a, v)
    assert loss(ra, ra, v) < 1e-9, "a voice against itself scores zero"
    assert loss(features(b, v), ra, v) > 5, "a different voice scores high"
    assert loss(features(hit(57, 0.05), v), ra, v) < loss(features(b, v), ra, v), "closer scores lower"
    with tempfile.TemporaryDirectory() as d:
        os.makedirs(os.path.join(d, "renders"))
        for name, x in (("ref.wav", a), (os.path.join("renders", "bd.wav"), b)):
            wavfile.write(os.path.join(d, name), SR, np.round(x * 32767).astype(np.int16))
        cfg = {"ref_dir": d, "renders": os.path.join(d, "renders"), "voices": {"bd": dict(v, ref="ref.wav")}}
        cmd_ab(cfg, ["bd"])
        assert len(read(os.path.join(d, "ab", "bd_ab.wav"))) > 3 * SR

        # A preset pattern at 120 BPM in 16ths (125 ms a step): kick on 0 4 8 12, hat on 2 6 10 14, both on 8.
        rng = np.random.default_rng(0)
        step, kick = int(0.125 * SR), hit(55, 0.15)  # rings on under the hats: they must still be found
        hat = sosfilt(HP2K, rng.standard_normal(int(0.1 * SR))) * np.exp(-np.arange(int(0.1 * SR)) / SR / 0.008) * 0.4
        pat = np.zeros(16 * step + SR // 2)
        for s in (0, 4, 8, 12):
            pat[s * step:s * step + len(kick)] += kick
        for s in (2, 6, 8, 10, 14):
            pat[s * step:s * step + len(hat)] += hat
        pat = np.concatenate([np.zeros(SR // 10), pat])
        from scipy.signal import resample_poly
        rec = os.path.join(d, "pattern.wav")  # recorded at 48 kHz, so hits must resample
        wavfile.write(rec, 48000, np.round(resample_poly(pat / np.abs(pat).max(), 160, 147) * 30000).astype(np.int16))
        cmd_hits(None, [rec, os.path.join(d, "hits"), "--bpm", "120"])
        found = [f for f in os.listdir(os.path.join(d, "hits")) if f.startswith("hit_")]
        assert len(found) == 8, f"8 onsets (0 2 4 6 8 10 12 14), found {len(found)}"
        steps = [round((find_onsets(read(rec, True))[i] - find_onsets(read(rec, True))[0]) / step) for i in range(8)]
        assert steps == [0, 2, 4, 6, 8, 10, 12, 14], steps
        cmd_pairs(None, [os.path.join(d, "hits")] * 2)
        cmd_abpair(None, [rec, rec, os.path.join(d, "pat_ab.wav")])

    # exclude: a tone inside an excluded band changes nothing; background: a constant whine under a hit goes away.
    ex = {"band": [40, 200], "exclude": [[3300, 3550]]}
    tone = 0.5 * np.sin(2 * np.pi * 3400 * t)  # 1700 whole cycles in 0.5 s
    a80 = hit(80, 0.15)
    base = band_dist(measure(from_onset(a80), ex["band"]), measure(from_onset(a80 + tone), ex["band"]))
    assert base > 3, f"the tone must matter without exclude ({base:.2f})"
    d = band_dist(measure(from_onset(a80), ex["band"], ex["exclude"]),
                  measure(from_onset(a80 + tone), ex["band"], ex["exclude"]))
    assert d < 0.5, f"an excluded tone leaves the band distance unchanged ({d:.2f})"
    # exclude never touches the time domain: a 55 Hz hit with 40-60 Hz excluded keeps its pitch and its decay.
    m = measure(from_onset(a), v["band"], [[40, 60]])
    assert abs(m["peak"] - 55) < 2 and 100 < m["sd20"] < 140, (m["peak"], m["sd20"])
    # A 48 Hz hum at -30 dB under a 300 Hz hit lengthens its broadband -40 dB decay but not its band-passed one,
    # and band_env with the hum excluded sees the clean hit.
    h300, hum = hit(300, 0.02), 10 ** (-30 / 20) * np.sin(2 * np.pi * 48 * t)
    mc, mh = measure(from_onset(h300), [100, 600]), measure(from_onset(h300 + hum), [100, 600])
    assert mh["d40"] > 2 * mc["d40"], (mh["d40"], mc["d40"])
    assert abs(mh["bp40"] / mc["bp40"] - 1) < 0.05 and abs(mh["bp20"] / mc["bp20"] - 1) < 0.05, (mh, mc)
    ec, eh = band_env(h300), band_env(h300 + hum, [[40, 60]])
    assert np.sqrt(np.mean((band_env(h300 + hum) - ec) ** 2)) > 3, "the hum must matter without exclude"
    assert np.sqrt(np.mean((eh - ec) ** 2)) < 2, np.sqrt(np.mean((eh - ec) ** 2))  # 10 dB without exclude
    whine = 0.3 * np.sin(2 * np.pi * 3400 * np.arange(SR) / SR)  # 1 s of whine; the hit starts at 0.5 s
    rec = whine.copy()
    rec[SR // 2:] += np.concatenate([a80, np.zeros(SR - SR // 2 - len(a80))])
    bgv = {"band": [40, 200], "background": True}
    seg, bg = rec[SR // 2 - MS:], rec[SR // 2 - MS - 50 * MS:SR // 2 - MS]
    def whine_db(y):
        X = np.abs(np.fft.rfft(y, 1 << 16)) ** 2
        f = np.fft.rfftfreq(1 << 16, 1 / SR)
        return 10 * np.log10(X[(f > 3300) & (f < 3550)].sum() / X.sum())
    before, after = whine_db(seg), whine_db(prepare(seg, bgv, bg))
    assert before - after > 20, f"whine {before:.1f} dB of the hit's power before, {after:.1f} after"
    dd = band_dist(measure(from_onset(prepare(seg, bgv, bg)), bgv["band"]), measure(from_onset(a80), bgv["band"]))
    d0 = band_dist(measure(from_onset(seg), bgv["band"]), measure(from_onset(a80), bgv["band"]))
    assert dd < d0 / 2, f"background-subtracted hit is closer to the clean hit ({dd:.2f}, was {d0:.2f})"
    # broadband noise under a hit is not touched by the background step (only the whine bands are)
    nz = np.random.default_rng(1).standard_normal(len(rec) - SR // 2 + MS) * 0.05
    seg2, bgn = a80[:len(nz)].copy(), rec[SR // 2 - MS - 50 * MS:SR // 2 - MS]
    seg2 = np.concatenate([seg2, np.zeros(len(nz) - len(seg2))]) + nz
    def outside(y):
        X = np.abs(np.fft.rfft(y, 1 << 16)) ** 2
        f = np.fft.rfftfreq(1 << 16, 1 / SR)
        return 10 * np.log10(X[(f > 500) & (f < 3000)].sum())
    dn = outside(subtract_background(seg2, bgn)) - outside(seg2)
    assert abs(dn) < 0.5, f"noise outside the whine bands changed by {dn:.2f} dB"

    # background_window: the 50 ms before the onset, from a synthetic index.csv and source WAV
    with tempfile.TemporaryDirectory() as d:
        os.makedirs(os.path.join(d, "hits", "x")), os.makedirs(os.path.join(d, "audio"))
        s2 = np.zeros(3 * SR)
        onset = 2.0
        o = int(onset * SR)
        s2[o - MS - 50 * MS:o - MS] = 0.25        # the window that must be found
        s2[o:o + 441] = 1.0                       # the hit (peak sets the normalisation)
        wavfile.write(os.path.join(d, "audio", SOURCE), SR, np.round(s2 * 30000).astype(np.int16))
        with open(os.path.join(d, "hits", "index.csv"), "w") as f:
            f.write(f"voice,file,time_s\nx,x/a.wav,{onset}\n")
        c2 = {"ref_dir": os.path.join(d, "hits")}
        w = background_window(c2, {"ref": "x/a.wav"}, np.ones(441))
        assert len(w) == 50 * MS and np.allclose(w, 0.25, atol=1e-3), "window on the 50 ms before the onset"
        try:
            background_window(c2, {"ref": "x/missing.wav"}, np.ones(441))
            raise AssertionError("a ref missing from index.csv must exit")
        except SystemExit:
            pass
    # body_measure: a strike 15 dB over a 100 ms noise body, then silence, under a -20 dB hum: the hum (below 1 kHz)
    # changes neither; an excluded band reaching Nyquist (a codec cut-off) filters, in band_env too.
    rng = np.random.default_rng(2)
    nb = sosfilt(BODY_HP, rng.standard_normal(SR // 2))
    gate = np.where(np.arange(SR // 2) < int(0.1 * SR), 1.0, 0.0) * np.where(np.arange(SR // 2) < 5 * MS, 10 ** 0.75, 1.0)
    hit = nb * gate
    for y in (hit, hit + 0.1 * np.abs(hit).max() * np.sin(2 * np.pi * 50 * np.arange(SR // 2) / SR)):
        c, b = body_measure(y / np.abs(y).max(), [[16000, 22050]])
        assert 95 < b < 106 and 12 < c < 17, (c, b)
    assert len(band_env(hit, [[16000, 22050]])) == len(band_env(hit))
    # loud_db: a full-scale 997 Hz sine reads -3.0 (BS.1770's reference); a spike that sets the peak 12 dB higher
    # takes about 12 dB off the noise hit's loudness against its peak (11: the spike's own energy adds about 1 dB).
    sine = np.sin(2 * np.pi * 997 * np.arange(SR) / SR)
    assert abs(loud_db(sine) + 3.0) < 0.1, loud_db(sine)
    spiked = hit.copy()
    spiked[100] = 4 * np.abs(hit).max()
    dl = loud_db(hit) - loud_db(spiked)
    assert 10.5 < dl < 12.5, dl
    # strike_body: a hit against itself is 0 in every band; 1-2 kHz noise added to the body only lifts the body's
    # 1-2 kHz bands, not its 8 kHz one nor the strike.
    nz = rng.standard_normal(SR // 2)
    metal = sosfilt(butter(4, 6000, "high", fs=SR, output="sos"), nz) * np.exp(-np.arange(SR // 2) / SR / 0.05)
    s0, b0 = strike_body(metal / np.abs(metal).max(), 200)
    assert all(np.all(np.abs(u - w) < 1e-9) for u, w in zip(strike_body(metal, 200), (s0, b0)))
    mid = sosfilt(butter(4, [1000, 2000], "band", fs=SR, output="sos"), rng.standard_normal(SR // 2))
    mid[:10 * MS] = 0
    s1, b1 = strike_body(metal + 0.2 * np.abs(metal).max() * mid / np.abs(mid).max(), 200)
    k12 = (SB_CENTRES > 1100) & (SB_CENTRES < 1800)
    k8 = np.append(SB_CENTRES == SB_CENTRES[np.argmin(np.abs(SB_CENTRES - 8000))], False)
    assert np.all(b1[:-1][k12] - b0[:-1][k12] > 6), b1 - b0
    assert np.all(np.abs(b1[k8] - b0[k8]) < 1) and np.all(np.abs(s1 - s0) < 1), (s1 - s0, b1 - b0)
    # strike_tilt: an 8 kHz ring (a tank rung by the switch-on) reads far lower than the same with a 0.5 ms
    # half-sine pulse under it (the bare L*dI/dt pulse: a click).
    tt = np.arange(SR // 10) / SR
    ring = np.sin(2 * np.pi * 8000 * tt) * np.exp(-tt / 0.0005)
    pulse = np.where(tt < 0.0005, np.sin(np.pi * tt / 0.0005), 0.0)
    assert strike_tilt(ring + 0.5 * pulse) - strike_tilt(ring) > 10, (strike_tilt(ring), strike_tilt(ring + 0.5 * pulse))
    # gate_click: identical runs read nothing; a noise body cut to a fifth for two samples at 30 ms (what backward
    # Euler does to a tank ringing near Nyquist) reads over -30 dB, at 30 ms.
    a = metal.copy()
    assert gate_click(a, a)[0] < -200
    cut = a.copy()
    cut[30 * MS:30 * MS + 2] *= 0.2
    lvl, at = gate_click(cut, a)
    assert lvl > -30 and abs(at - 30) < 0.1, (lvl, at)
    # The SNARE (round 7): a 225 Hz tone decaying in 10 ms over a 100 ms noise body, under a 250 Hz background at
    # -40 dB (the recording's tail). The whole file's window finds the background, peak_ms the tone; tone_noise reads the
    # body's noise 6 dB up when the body (after the strike) is doubled, the tone and the strike unmoved; noise_body makes
    # the loss see it.
    ts = np.arange(int(0.4 * SR)) / SR
    tone = np.sin(2 * np.pi * 225 * ts) * np.exp(-ts / 0.01)
    body = sosfilt(BODY_HP, rng.standard_normal(len(ts))) * np.where(ts < 0.1, 0.01, 0.0)
    strike = np.where(ts < 0.005, 10 ** (10 / 20), 1.0)  # the noise's strike, 10 dB over its body
    bgd = 10 ** (-40 / 20) * np.sin(2 * np.pi * 250 * ts)
    sn, sn2 = tone + body * strike + bgd, tone + body * strike * np.where(ts < 0.009, 1.0, 2.0) + bgd
    assert abs(measure(from_onset(sn), [150, 400])["peak"] - 225) > 10, "the whole file's window misses the tone"
    assert abs(measure(from_onset(sn), [150, 400], None, 100)["peak"] - 225) < 2, "peak_ms finds it"
    a0, a1 = tone_noise(from_onset(sn), 225), tone_noise(from_onset(sn2), 225)
    assert abs(a1[3] - a0[3] - 6) < 1 and abs(a1[2] - a0[2]) < 0.5 and abs(a1[0] - a0[0]) < 0.5, (a0, a1)
    vs = {"band": [150, 400], "pitched": True, "peak_ms": 100}
    vn = dict(vs, noise_body=True)
    gain = loss(features(sn2, vn), features(sn, vn), vn) - loss(features(sn2, vs), features(sn, vs), vs)
    assert gain > 2, f"noise_body adds the body's strike and length to the loss ({gain:.2f})"
    print("SELFTEST OK")


def main():
    argv = sys.argv[1:]
    config = "tools/voices.json"
    if "--config" in argv:
        i = argv.index("--config")
        config = argv[i + 1]
        del argv[i:i + 2]
    cmds = {"compare": cmd_compare, "bands": cmd_bands, "ab": cmd_ab, "tune": cmd_tune, "selftest": cmd_selftest,
            "gateclick": cmd_gateclick,
            "abpair": cmd_abpair, "hits": cmd_hits, "pairs": cmd_pairs}
    if not argv or argv[0] not in cmds:
        sys.exit(__doc__)
    no_config = ("selftest", "abpair", "hits", "pairs")
    cmds[argv[0]](None if argv[0] in no_config else load_config(config), argv[1:])


if __name__ == "__main__":
    main()
