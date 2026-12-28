#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Demake's sample bank (docs/plan.md, 2.4 and 2.5): the owner's recordings,
cut, looped and encoded as 4-bit block ADPCM into firmware/gen/dmk_samples.h,
with a row each in assets/samples/PROCESSING.md.

  .venv/bin/python tools/gen_samples.py [--wav build/samples]

The originals are read from SRC (untouched) and never written. Each sound
keeps a sanitized version of its original filename (spaces preserved, trailing
'L' loop flag stripped when present, max 12 chars).
"""
import argparse
import re
import struct
import wave
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "firmware" / "gen" / "dmk_samples.h"
DOC = ROOT / "assets" / "samples" / "PROCESSING.md"
SRC = ROOT / "mysamples"
KIT_SRC = SRC / "kit"

# Exceptions de traitement par nom de fichier exact (ex. "piano long.wav").
# Options supportées :
#   - "noloop": désactive la boucle (one-shot / key)
#   - "nocrop": conserve la durée d'origine (pas de limite SUS_CUT / ONE_MAX)
#   - "kind":   force optionnellement le type ("pad", "key", "pluck", "bass")
EXCEPTIONS: dict[str, dict[str, object]] = {
    "piano long.wav": {"noloop": True, "nocrop": True},
    "piano long 2.wav": {"noloop": True, "nocrop": True},

}

# Input fallback/reference constants; actual WAV metadata is read per file.
DEFAULT_SR_IN = 48000
FILTERS = [(0, 0), (60, 0), (115, -52), (98, -55), (122, -60)]
BANK_A = 32  # the FM-1's bank in the app slot (2.5); the owner picks it

# Cut and loop duration constants (in seconds).
# Keep current defaults for now; to target ~3 s sustained audio and ~2 s loop:
#   SUS_CUT = 3.0, LOOP_MIN = 1.5, LOOP_MAX = 2.0, ONE_MAX = 3.0
# (Ensure LOOP_MAX < SUS_CUT and crossfade XF_SEC fits comfortably inside the loop.)
SUS_CUT = 3.0 #0.9
LOOP_MIN = 0.3 #0.3 1.5
LOOP_MAX = 2.0 #0.45
ONE_MAX = 3.0 #1.2
CROSSFADE_SEC = 0.08
LOOP_TAIL_WAV_SEC = 3.0
# trim silence at start
TRIM_DB = -55.0        # Threshold relative to peak (or floor) to detect signal onset
TRIM_PREROLL_SEC = 0.015  # Keep a short pre-roll just before the attack

MAX_NAME_LEN = 12


def sanitize_sample_name(stem: str, used_names: set[str]) -> str:
    """Build a unique C-safe sample name from the original filename stem,
    stripping a leading 'JS' prefix and trailing 'L' loop marker, preserving
    spaces, and limiting to MAX_NAME_LEN chars."""
    cleaned = re.sub(r"^js[\s_-]*", "", stem, flags=re.IGNORECASE)
    cleaned = re.sub(r"L$", "", cleaned)
    cleaned = re.sub(r"[^A-Za-z0-9 _-]", "_", cleaned)
    cleaned = re.sub(r"_+", "_", cleaned).strip(" _")
    if not cleaned:
        cleaned = "sample"

    base = cleaned[:MAX_NAME_LEN].rstrip(" ")
    if not base:
        base = "sample"

    if base not in used_names:
        used_names.add(base)
        return base

    idx = 1
    while True:
        suffix = f"_{idx}"
        prefix = cleaned[: MAX_NAME_LEN - len(suffix)].rstrip(" ")
        candidate = f"{prefix}{suffix}"
        if candidate not in used_names:
            used_names.add(candidate)
            return candidate
        idx += 1


def _decode_pcm_frames(raw: bytes, sampwidth: int) -> np.ndarray:
    """Decode raw WAV PCM bytes into normalized float64 samples in [-1.0, 1.0)."""
    if sampwidth == 1:
        arr = np.frombuffer(raw, dtype=np.uint8).astype(np.float64)
        return (arr - 128.0) / 128.0
    if sampwidth == 2:
        arr = np.frombuffer(raw, dtype="<i2").astype(np.float64)
        return arr / 32768.0
    if sampwidth == 3:
        n_samples = len(raw) // 3
        b = np.frombuffer(raw[: n_samples * 3], dtype=np.uint8).reshape(n_samples, 3)
        raw32 = np.zeros((n_samples, 4), dtype=np.uint8)
        raw32[:, :3] = b
        sign_mask = (b[:, 2] & 0x80) != 0
        raw32[sign_mask, 3] = 0xFF
        arr = raw32.view("<i4").reshape(-1).astype(np.float64)
        return arr / 8388608.0
    if sampwidth == 4:
        arr = np.frombuffer(raw, dtype="<i4").astype(np.float64)
        return arr / 2147483648.0
    raise ValueError(f"Unsupported WAV sample width: {sampwidth} bytes")


def _read_riff_wav(path: Path) -> tuple[np.ndarray, int, int]:
    """Read PCM (format 1), IEEE float (format 3), or extensible WAV files."""
    with open(path, "rb") as f:
        riff, _size, wave_id = struct.unpack("<4sI4s", f.read(12))
        if riff != b"RIFF" or wave_id != b"WAVE":
            raise ValueError(f"Not a RIFF/WAVE file: {path}")

        fmt_tag = nch = sr = sampwidth = 0
        subformat = None
        data = b""

        while True:
            hdr = f.read(8)
            if len(hdr) < 8:
                break
            chunk_id, chunk_size = struct.unpack("<4sI", hdr)
            chunk_data = f.read(chunk_size)
            if chunk_size & 1:
                f.seek(1, 1)

            if chunk_id == b"fmt ":
                fmt_tag, nch, sr, _byte_rate, _block_align, bits = struct.unpack(
                    "<HHIIHH", chunk_data[:16]
                )
                sampwidth = bits // 8
                if fmt_tag == 0xFFFE and len(chunk_data) >= 40:
                    subformat = struct.unpack("<I", chunk_data[24:28])[0]
            elif chunk_id == b"data":
                data = chunk_data
                break

    effective_fmt = subformat if (fmt_tag == 0xFFFE and subformat is not None) else fmt_tag

    if effective_fmt == 3:
        if sampwidth == 4:
            x = np.frombuffer(data, dtype="<f4").astype(np.float64)
        elif sampwidth == 8:
            x = np.frombuffer(data, dtype="<f8").astype(np.float64)
        else:
            raise ValueError(f"Unsupported float WAV width: {sampwidth} bytes in {path}")
        return x, sr, nch

    if effective_fmt == 1:
        return _decode_pcm_frames(data, sampwidth), sr, nch

    raise ValueError(f"Unsupported WAV format tag {effective_fmt} in {path}")


# Trailing silence trimming constants (only cuts when effectively at zero).
TRIM_TAIL_DB = -90.0
TRIM_TAIL_ABS = 1e-4
TRIM_POSTROLL_SEC = 0.010


def trim_silence(
    x: np.ndarray,
    sr: int,
    lead_db: float = TRIM_DB,
    preroll_sec: float = TRIM_PREROLL_SEC,
    tail_db: float = TRIM_TAIL_DB,
    tail_abs: float = TRIM_TAIL_ABS,
    postroll_sec: float = TRIM_POSTROLL_SEC,
    path: Path | None = None,
) -> np.ndarray:
    """Trim leading silence and near-zero trailing silence in a single pass."""
    n = len(x)
    if n < 2:
        return x

    frame = max(1, int(0.005 * sr))
    abs_x = np.abs(x)
    peak = float(abs_x.max())
    if peak <= 1e-12:
        return x

    sq = np.concatenate([np.zeros(frame, dtype=np.float64), x * x])
    csum = np.cumsum(sq)
    rms = np.sqrt(np.maximum((csum[frame:] - csum[:-frame]) / frame, 0.0))

    floor = float(np.percentile(rms, 10))
    lead_thresh = max(peak * (10.0 ** (lead_db / 20.0)), floor * 4.0)
    lead_hits = np.flatnonzero(rms >= lead_thresh)
    start = max(0, int(lead_hits[0]) - int(preroll_sec * sr)) if len(lead_hits) else 0

    tail_thresh = max(peak * (10.0 ** (tail_db / 20.0)), tail_abs)
    tail_hits = np.flatnonzero(abs_x >= tail_thresh)
    end = min(n, int(tail_hits[-1]) + int(postroll_sec * sr) + 1) if len(tail_hits) else n

    if start >= end:
        return x

    if path is not None and (start > 0 or end < n):
        print(
            f"  trimmed {start / sr * 1000:.1f} ms lead, "
            f"{(n - end) / sr * 1000:.1f} ms tail ({path.name})"
        )
    return x[start:end]


def load(path: Path) -> tuple[np.ndarray, int]:
    """Read a WAV file using its metadata, convert to mono float64, remove DC."""
    print(path)
    try:
        with wave.open(str(path), "rb") as w:
            sr_in = w.getframerate()
            nch = w.getnchannels()
            sampwidth = w.getsampwidth()
            raw = w.readframes(w.getnframes())
        x = _decode_pcm_frames(raw, sampwidth)
    except wave.Error:
        x, sr_in, nch = _read_riff_wav(path)

    if nch > 1:
        usable = (len(x) // nch) * nch
        x = x[:usable].reshape(-1, nch).mean(axis=1)
    if len(x) == 0:
        return np.zeros(1, dtype=np.float64), sr_in
    peak = float(np.max(np.abs(x)))
    if peak > 1.0:
        x = x / peak
    x = x - x.mean()
    x = trim_silence(x, sr_in, path=path)
    return x, sr_in


def yin(x: np.ndarray, sr: int, fmin: float = 40.0, fmax: float = 1200.0) -> float:
    """The fundamental (Hz) of a held note, the median of YIN over windows of its sustain."""
    win = 2048
    tmax, tmin = int(sr / fmin), max(1, int(sr / fmax))
    if len(x) <= win + tmax + 1:
        return 261.63
    start_min = min(int(0.25 * sr), max(0, len(x) - win - tmax - 1))
    start_max = min(len(x) - win - tmax, int(1.6 * sr))
    if start_max <= start_min:
        start_min, start_max = 0, len(x) - win - tmax
    step = max(1, win // 2)
    fs = []
    for s in range(start_min, start_max, step):
        f = x[s : s + win + tmax]
        d = np.array([np.sum((f[:win] - f[t : t + win]) ** 2) for t in range(tmax)])
        c = np.cumsum(d[1:])
        cm = np.ones(tmax)
        cm[1:] = d[1:] * np.arange(1, tmax) / np.maximum(c, 1e-12)
        idx = np.where(cm[tmin:] < 0.15)[0]
        t = (idx[0] + tmin) if len(idx) else int(np.argmin(cm[tmin:]) + tmin)
        while t + 1 < tmax and cm[t + 1] < cm[t]:
            t += 1
        if 1 <= t < tmax - 1:
            a, b, cc = cm[t - 1], cm[t], cm[t + 1]
            t = t + 0.5 * (a - cc) / max(a - 2 * b + cc, 1e-12)
        if t > 0:
            fs.append(sr / t)
    return float(np.median(fs)) if fs else 261.63


def note_of(x: np.ndarray, sr: int) -> tuple[int, int]:
    """Root MIDI note and cents offset from YIN + spectrum check."""
    f0 = yin(x, sr)
    i0 = min(int(0.4 * sr), max(0, len(x) - 2))
    i1 = min(len(x), int(1.4 * sr))
    seg = x[i0:i1] if i1 > i0 + 16 else x
    sp = np.abs(np.fft.rfft(seg * np.hanning(len(seg))))
    fr = np.fft.rfftfreq(len(seg), 1.0 / sr)
    band_all = sp[(fr > 40) & (fr < 4000)]
    top = band_all.max() if len(band_all) else 1.0
    for c in (36, 48, 60, 72):
        fc = 440.0 * 2.0 ** ((c - 69) / 12.0)
        if fc < f0 * 0.95 and f0 / fc < 3.2:
            band = (fr > fc * 0.97) & (fr < fc * 1.03)
            if band.any() and sp[band].max() > 0.25 * top:
                k = int(np.argmax(np.where(band, sp, 0)))
                f0 = float(fr[k])
                break
    midi = 69.0 + 12.0 * np.log2(max(f0, 1e-6) / 440.0)
    root = int(round(midi))
    return root, int(np.clip(round((midi - root) * 100), -50, 50))


def resample(x: np.ndarray, sr_in: int, sr_out: int, taps: int = 48) -> np.ndarray:
    """Band-limited resampling: a Kaiser-windowed sinc from sr_in to sr_out."""
    if sr_in == sr_out:
        return x.copy()
    r = sr_out / float(sr_in)
    n_out = max(1, int(len(x) * r))
    t = np.arange(n_out, dtype=np.float64) / r
    fc = 0.45 * min(1.0, r) * 2.0
    k0 = np.floor(t).astype(np.int64)
    y = np.zeros(n_out, dtype=np.float64)
    beta = 8.0
    denom = np.i0(beta)
    for j in range(-taps, taps + 1):
        k = k0 + j
        valid = (k >= 0) & (k < len(x))
        d = t - k
        win = np.i0(beta * np.sqrt(np.clip(1.0 - (d / (taps + 1)) ** 2, 0.0, 1.0))) / denom
        h = fc * np.sinc(fc * d) * win
        y[valid] += x[k[valid]] * h[valid]
    return y


def rms_env(x: np.ndarray, sr: int, win: float = 0.02) -> np.ndarray:
    n = max(1, int(win * sr))
    p = np.convolve(x * x, np.ones(n) / n, mode="same")
    return np.sqrt(np.maximum(p, 0.0))


KINDS = ["pad", "key", "pluck", "bass"]


def kind_of(x: np.ndarray, sr: int, root: int) -> tuple[str, float, float]:
    env = rms_env(x, sr)
    pk = float(env.max()) + 1e-12
    att = float(np.argmax(env > 0.9 * pk)) / sr
    if len(x) > 1.95 * sr:
        end = float(env[int(1.75 * sr) : int(1.95 * sr)].mean()) / pk
    else:
        tail_n = max(1, int(0.2 * sr))
        end = float(env[-tail_n:].mean()) / pk
    if root <= 43:
        return "bass", att, end
    if att < 0.03 and end < 0.1:
        return "pluck", att, end
    if att < 0.05 and end < 0.5:
        return "key", att, end
    return "pad", att, end


def cut_and_loop(
    y: np.ndarray,
    sr: int,
    kind: str,
    end_level: float,
    force_loop: bool = False,
    noloop: bool = False,
    nocrop: bool = False,
):
    """Cut the sample, pick a block-aligned loop (28 samples/block), and bake crossfade."""
    block_sz = 28
    y = y.copy()

    if noloop:
        if nocrop:
            n = max(block_sz, (len(y) // block_sz) * block_sz)
            y = y[:n].copy()
        else:
            env = rms_env(y, sr)
            pk = float(env.max())
            below = np.where(env < pk * 10.0 ** (-50.0 / 20.0))[0]
            below = below[below > np.argmax(env)]
            n = min(len(y), int(ONE_MAX * sr), int(below[0]) if len(below) else len(y))
            n = max(block_sz, (n // block_sz) * block_sz)
            y = y[:n]
        fo = min(int(0.05 * sr), max(1, n // 4))
        if fo > 0 and n > fo:
            y[-fo:] *= np.linspace(1.0, 0.0, fo)
        return y, None, None

    if (not force_loop) and kind in ("pluck", "key") and end_level < 0.15:
        env = rms_env(y, sr)
        pk = float(env.max())
        below = np.where(env < pk * 10.0 ** (-50.0 / 20.0))[0]
        below = below[below > np.argmax(env)]
        n = min(len(y), int(ONE_MAX * sr), int(below[0]) if len(below) else len(y))
        n = max(block_sz, (n // block_sz) * block_sz)
        y = y[:n]
        fo = min(int(0.05 * sr), max(1, n // 4))
        y[-fo:] *= np.linspace(1.0, 0.0, fo)
        return y, None, None

    target_len = len(y) if nocrop else min(len(y), int(SUS_CUT * sr))
    n = max(block_sz * 2, (target_len // block_sz) * block_sz)
    lend = n // block_sz
    xf = min(int(CROSSFADE_SEC * sr), max(1, n // 8))
    w = min(int(0.025 * sr), max(1, xf))

    min_blocks = max(1, int(LOOP_MIN * sr) // block_sz)
    max_blocks = max(min_blocks, int(LOOP_MAX * sr) // block_sz)
    lo_b = max(1, lend - max_blocks)
    hi_b = max(lo_b, lend - min_blocks)

    best, bstart = -2.0, None
    for lb in range(lo_b, hi_b + 1):
        s = lb * block_sz
        if s - xf - w < 0 or n - w < 0:
            continue
        a, b = y[n - w : n], y[s - w : s]
        norm = np.linalg.norm(a) * np.linalg.norm(b) + 1e-12
        sc = float(np.dot(a, b) / norm)
        lv = min(np.std(a), np.std(b)) / (max(np.std(a), np.std(b)) + 1e-12)
        sc = sc * 0.7 + lv * 0.3
        if sc > best:
            best, bstart = sc, lb

    if bstart is None:
        bstart = max(0, lend - min(lend - 1, max(1, min_blocks)))
    s = bstart * block_sz
    if s >= xf and n >= xf:
        t = np.linspace(0.0, np.pi / 2.0, xf)
        y[n - xf : n] = y[n - xf : n] * np.cos(t) + y[s - xf : s] * np.sin(t)
    return y[:n], bstart, lend


def encode(x16: np.ndarray):
    """PS-style 4-bit block ADPCM: 16-byte blocks of 28 samples."""
    n = len(x16) // 28
    out = bytearray()
    dec = np.zeros(n * 28, np.int64)
    states = []
    s1 = s2 = 0
    cand = [(f, s) for f in range(5) for s in range(13)]
    f0_arr = np.array([FILTERS[f][0] for f, _ in cand], np.int64)
    f1_arr = np.array([FILTERS[f][1] for f, _ in cand], np.int64)
    sh_arr = np.array([s for _, s in cand], np.int64)
    for b in range(n):
        states.append((s1, s2))
        blk = x16[b * 28 : (b + 1) * 28].astype(np.int64)
        p1 = np.full(len(cand), s1, np.int64)
        p2 = np.full(len(cand), s2, np.int64)
        err = np.zeros(len(cand), np.float64)
        nib = np.zeros((len(cand), 28), np.int64)
        for i in range(28):
            pred = (p1 * f0_arr + p2 * f1_arr + 32) >> 6
            e = blk[i] - pred
            q = np.clip(np.round(e * (2.0 ** sh_arr) / 4096.0).astype(np.int64), -8, 7)
            d = np.clip(((q << 12) >> sh_arr) + pred, -32768, 32767)
            err += (blk[i] - d) ** 2.0
            nib[:, i] = q
            p2 = p1
            p1 = d
        k = int(np.argmin(err))
        f, s = cand[k]
        out += bytes([(f << 4) | s, 0])
        for i in range(0, 28, 2):
            out.append((int(nib[k, i]) & 15) | ((int(nib[k, i + 1]) & 15) << 4))
        for i in range(28):
            pred = (s1 * FILTERS[f][0] + s2 * FILTERS[f][1] + 32) >> 6
            q = int(nib[k, i])
            d = max(-32768, min(32767, ((q << 12) >> s) + pred))
            dec[b * 28 + i] = d
            s2, s1 = s1, d
    return bytes(out), dec, states


def write_wav(path: Path, x: np.ndarray, sr: int) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with wave.open(str(path), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(sr)
        w.writeframes(np.clip(x, -32768, 32767).astype(np.int16).tobytes())


def encode_entry(num: int, path: Path, used_names: set[str], is_kit: bool = False) -> dict:
    exc = EXCEPTIONS.get(path.name, {})
    noloop = bool(exc.get("noloop", False))
    nocrop = bool(exc.get("nocrop", False))
    kind_override = exc.get("kind")

    force_loop = (not is_kit) and (not noloop) and path.stem.endswith("L")
    x, sr_in = load(path)
    name = sanitize_sample_name(path.stem, used_names)

    win = np.hanning(len(x))
    spec = np.abs(np.fft.rfft(x * win)) ** 2
    fr = np.fft.rfftfreq(len(x), 1.0 / sr_in)
    hi = 10 * np.log10(spec[fr > 4500].sum() / (spec.sum() + 1e-20) + 1e-20)
    lo = 10 * np.log10(spec[fr > 3500].sum() / (spec.sum() + 1e-20) + 1e-20)
    sr = 22050 if hi > -35 else 11025 if lo > -48 else 8000

    y = resample(x, sr_in, sr)

    if is_kit:
        root, cents = 60, 0
        kind = "pluck"
        block_sz = 28
        n = max(block_sz, (len(y) // block_sz) * block_sz)
        y = y[:n].copy()
        fo = min(int(0.02 * sr), max(1, n // 8))
        if fo > 0 and n > fo:
            y[-fo:] *= np.linspace(1.0, 0.0, fo)
        l0, l1 = None, None
    else:
        root, cents = note_of(x, sr_in)
        kind, _att, endl = kind_of(y, sr, root)
        if noloop:
            kind = "key"
        if isinstance(kind_override, str) and kind_override in KINDS:
            kind = kind_override
        y, l0, l1 = cut_and_loop(
            y,
            sr,
            kind,
            endl,
            force_loop=force_loop,
            noloop=noloop,
            nocrop=nocrop,
        )

    y = y / (np.abs(y).max() + 1e-12) * 0.891
    fi = max(1, int(0.002 * sr))
    y[:fi] *= np.linspace(0.0, 1.0, fi)

    x16 = np.round(y * 32767).astype(np.int64)
    x16 = np.concatenate([x16, np.zeros((-len(x16)) % 28, np.int64)])
    data, dec, states = encode(x16)
    snr = 10 * np.log10(
        np.sum(x16.astype(float) ** 2) / (np.sum((x16 - dec).astype(float) ** 2) + 1e-9)
    )
    blocks = len(data) // 16
    loop = (not is_kit) and (not noloop) and (l0 is not None)
    ls = states[l0] if loop else (0, 0)
    seg = np.array_split(np.abs(dec), 48)
    env = [min(255, int(round(255 * float(g.max()) / 32767))) for g in seg]
    cen = float((fr * spec).sum() / (spec.sum() + 1e-20))

    return dict(
        num=num,
        name=name,
        kind=kind,
        root=root,
        cents=cents,
        sr=sr,
        blocks=blocks,
        cen=cen,
        snr=snr,
        dec=dec,
        l0=l0 if loop else 0,
        l1=l1 if loop else blocks,
        loop=loop,
        ls=ls,
        data=data,
        env=env,
        loop_s=(l1 - l0) * 28 / sr if loop else 0,
        is_kit=is_kit,
    )


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--wav", help="write each encoded sound, decoded, looped to 3 s, here")
    a = ap.parse_args()
    files = sorted(SRC.glob("*.wav"))
    kit_files = sorted(KIT_SRC.glob("*.wav")) if KIT_SRC.is_dir() else []
    if not files and not kit_files:
        raise SystemExit(f"no recordings in {SRC}")

    rows, entries = [], []
    used_names: set[str] = set()

    num = 1
    for f in files:
        entries.append(encode_entry(num, f, used_names, is_kit=False))
        num += 1

    pads = sorted((e for e in entries if e["kind"] == "pad"), key=lambda e: e["cen"])
    keys = sorted((e for e in entries if e["kind"] == "key"), key=lambda e: e["cen"])
    if pads:
        for i, e in enumerate(pads):
            e["scene"] = (3, 6, 10, 4, 11, 2, 8, 0)[i * 8 // len(pads)]
    if keys:
        for i, e in enumerate(keys):
            e["scene"] = (1, 7, 5)[i * 3 // len(keys)]
    basses = [e for e in entries if e["kind"] == "bass"]
    for i, e in enumerate(basses):
        e["scene"] = 10 if i < len(basses) // 2 else 12
    for e in entries:
        if e["kind"] == "pluck":
            e["scene"] = 9
        if "scene" not in e:
            e["scene"] = 0

    kit_entries = []
    for f in kit_files:
        ke = encode_entry(num, f, used_names, is_kit=True)
        ke["scene"] = 0
        kit_entries.append(ke)
        num += 1

    all_entries = entries + kit_entries
    for e in all_entries:
        assert len(e["name"]) <= MAX_NAME_LEN, e["name"]
        num_e, name, kind, root, cents, sr, blocks = (
            e["num"],
            e["name"],
            e["kind"],
            e["root"],
            e["cents"],
            e["sr"],
            e["blocks"],
        )
        loop_txt = f"{e['loop_s']:.2f} s" if e["loop"] else "one-shot"
        rows.append(
            f"| {num_e:02d} | {name} | {kind} | {root} | {cents:+d} | {sr} | "
            f"{blocks * 28 / sr:.2f} s | {loop_txt} | {e['snr']:.1f} dB | {len(e['data'])} B |"
        )
        nn = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"][root % 12] + str(root // 12 - 1)
        print(
            f"{num_e:02d} {name:12s} {kind:5s} {nn:>3s}{cents:+3d}c {sr:5d} Hz {blocks * 28 / sr:4.2f} s "
            f"{'loop' if e['loop'] else 'one '} SNR {e['snr']:4.1f} dB {len(e['data']):6d} B"
        )
        if a.wav:
            pcm = e["dec"].astype(float)
            if e["loop"]:
                body, lp = pcm[: e["l1"] * 28], pcm[e["l0"] * 28 : e["l1"] * 28]
                target_samples = int(LOOP_TAIL_WAV_SEC * sr)
                while len(body) < target_samples and len(lp) > 0:
                    body = np.concatenate([body, lp])
                pcm = body[:target_samples]
            write_wav(Path(a.wav) / f"{num_e:02d}_{name}.wav", pcm, sr)

    order = sorted(entries, key=lambda e: (e["kind"] == "pad", e["num"]))
    bank_a = order[:BANK_A]
    rest = [e for e in entries if e not in bank_a]
    bank_a = sorted(bank_a, key=lambda e: e["num"])
    ordered = bank_a + rest + kit_entries
    kit_start = len(bank_a) + len(rest)
    first_idx = {}
    for k in ("pad", "key", "pluck"):
        first_idx[k] = next((i for i, e in enumerate(ordered) if e["kind"] == k), 0)

    header_lines = [
        "/* SPDX-License-Identifier: GPL-3.0-only */",
        "/* generated by tools/gen_samples.py from the owner's recordings: do not edit */",
        "#pragma once",
        "#include <stdint.h>",
        "",
        "typedef struct {",
        "    char name[13];",
        "    uint8_t root;",
        "    int8_t cents;",
        "    uint8_t loops;",
        "    uint8_t kind;",
        "    uint8_t scene;",
        "    uint32_t rate_q16;",
        "    uint16_t blocks, loop0, loop1;",
        "    int16_t ls1, ls2;",
        "    const uint8_t *data;",
        "    uint8_t env[48];",
        "} dmk_sample_t;",
        "",
        f"#define DMK_BANK_A {BANK_A}",
        "#ifndef DMK_SAMPLES_N",
        f"#define DMK_SAMPLES_N {len(ordered)}",
        "#endif",
        f"#define NKIT_SAMPLES {len(kit_entries)}",
        f"#define KIT_START {kit_start}",
        f"#define DMK_FIRST_PAD {first_idx['pad']}",
        f"#define DMK_FIRST_KEY {first_idx['key']}",
        f"#define DMK_FIRST_PLUCK {first_idx['pluck']}",
        "#define DMK_SCENES 13",
        "",
    ]
    for i, e in enumerate(ordered):
        header_lines.append(f"#if DMK_SAMPLES_N > {i}")
        header_lines.append(
            f"static const uint8_t SMP{i:02d}[{len(e['data'])}] = {{"
            + ",".join(map(str, e["data"]))
            + "};"
        )
        header_lines.append("#endif")
    header_lines.append("static const dmk_sample_t DMK_SAMPLES[DMK_SAMPLES_N] = {")
    for i, e in enumerate(ordered):
        rq = round(e["sr"] * 65536 / 44100)
        header_lines.append(f"#if DMK_SAMPLES_N > {i}")
        header_lines.append(
            f"    {{\"{e['name']}\", {e['root']}, {e['cents']}, {int(e['loop'])}, {KINDS.index(e['kind'])}, "
            f"{e['scene']}, {rq}u, {e['blocks']}, {e['l0']}, {e['l1']}, {e['ls'][0]}, {e['ls'][1]}, SMP{i:02d}, {{"
            + ",".join(map(str, e["env"]))
            + f"}}}},   /* {e['num']:02d}, {e['kind']} */"
        )
        header_lines.append("#endif")
    header_lines.append("};")

    OUT.parent.mkdir(parents=True, exist_ok=True)
    OUT.write_text("\n".join(header_lines) + "\n")
    tot = sum(len(e["data"]) for e in ordered)
    ta = sum(len(e["data"]) for e in bank_a)
    print(
        f"{OUT.relative_to(ROOT)}: {len(ordered)} sounds ({len(kit_entries)} kit), "
        f"{tot} B ({ta} B in bank A, the first {BANK_A})"
    )
    if tot > 362000:
        print("Warning! Probably too much, over 362'000")

    DOC.parent.mkdir(parents=True, exist_ok=True)
    DOC.write_text(
        "# The sample bank\n\n"
        "| # | Name | Kind | Root | Cents | Rate | Cut | Loop | SNR | Size |\n"
        "| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |\n"
        + "\n".join(rows)
        + "\n"
    )
    print(DOC.relative_to(ROOT))


if __name__ == "__main__":
    main()