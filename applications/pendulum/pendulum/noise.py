"""Exploration noise at the agent rate (100 Hz), CONTRACT.md sections 3 and 5.

* Gaussian(sigma): sigma * N(0, 1)
* Song(bin_path, sigma): song exploration as on feature/uz_m4inverter_4machines_rl. The song is the
  int16 interleaved (direct, quadrature) PCM at 10 kHz that applications/pt1/music/convert_music.py
  writes (``uz_music_song_data_N.bin``). The firmware advances the player every ISR (10 kHz) and the
  agent uses the current ``.direct`` frame every 100th ISR, i.e. every 100th frame here. The song
  replaces the gaussian noise; its position carries over between episodes and wraps at the end.
* ``Song.demo(sigma)`` synthesises a song in memory (no audio files / ffmpeg needed).
* ``sigma_schedule`` -- geometric decay from sigma0 to sigma_final.

``sample(n)`` returns n consecutive agent-step values; ``sample_batch(n_envs, n_steps)`` returns
(n_steps, n_envs): for the song, env i plays the i-th consecutive episode segment.
"""

from __future__ import annotations

from pathlib import Path

import numpy as np

SONG_RATE_HZ = 10_000
DECIMATION = 100
FULL_SCALE = 32768.0


class Gaussian:
    name = "gaussian"

    def __init__(self, sigma: float, seed: int = 0):
        self.sigma = float(sigma)
        self.rng = np.random.default_rng(seed)

    def sample(self, n: int) -> np.ndarray:
        return (self.sigma * self.rng.standard_normal(n)).astype(np.float32)

    def sample_batch(self, n_envs: int, n_steps: int) -> np.ndarray:
        return (self.sigma * self.rng.standard_normal((n_steps, n_envs))).astype(np.float32)


class Song:
    name = "song"

    def __init__(self, pcm: np.ndarray, sigma: float, decimation: int = DECIMATION, start: int = 0):
        """pcm: int16 array (frames, channels) at 10 kHz, channel 0 = direct."""
        pcm = np.asarray(pcm)
        if pcm.ndim == 1:
            pcm = pcm[:, None]
        if pcm.shape[0] < decimation:
            raise ValueError("song shorter than one agent step")
        self.direct = pcm[:, 0].astype(np.float32) / FULL_SCALE
        self.sigma = float(sigma)
        self.decimation = int(decimation)
        self.position = int(start) % self.direct.shape[0]  # in 10 kHz frames

    @classmethod
    def from_bin(cls, path, sigma: float, channels: int = 2, **kw) -> "Song":
        raw = np.fromfile(Path(path), dtype="<i2")
        if raw.size % channels:
            raise ValueError(f"{path}: size is not a multiple of {channels} channels")
        return cls(raw.reshape(-1, channels), sigma, **kw)

    @classmethod
    def from_audio(cls, path, sigma: float, **kw) -> "Song":
        """Decode any ffmpeg-readable file with the RL branch's converter (same filters/normalisation)."""
        import importlib.util

        conv_path = Path(__file__).resolve().parents[2] / "pt1" / "music" / "convert_music.py"
        spec = importlib.util.spec_from_file_location("convert_music", conv_path)
        conv = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(conv)
        return cls(conv.frames(conv.decode(path)), sigma, **kw)

    @classmethod
    def demo(cls, sigma: float, seconds: float = 60.0, seed: int = 1, **kw) -> "Song":
        """Synthetic melody (pentatonic notes with envelopes) at 10 kHz, normalised like a converted song."""
        rng = np.random.default_rng(seed)
        n = int(seconds * SONG_RATE_HZ)
        t = np.arange(n) / SONG_RATE_HZ
        out = np.zeros(n)
        note_len = int(0.25 * SONG_RATE_HZ)
        scale = 220.0 * 2 ** (np.array([0, 2, 4, 7, 9, 12, 14, 16]) / 12)
        for start in range(0, n, note_len):
            f = rng.choice(scale) * rng.choice([0.5, 1.0, 2.0])
            seg = slice(start, min(start + note_len, n))
            env = np.exp(-np.linspace(0, 4, seg.stop - seg.start))
            out[seg] += env * np.sin(2 * np.pi * f * t[seg])
        # slow "bass line" so that the decimated (100 Hz) signal keeps structure
        out += 0.5 * np.sin(2 * np.pi * 0.7 * t) * np.sin(2 * np.pi * 3.1 * t)
        out /= np.percentile(np.abs(out), 99.5)
        pcm = (np.clip(out, -1, 1) * 32767).astype(np.int16)
        return cls(np.stack([pcm, pcm], axis=1), sigma, **kw)

    def sample(self, n: int) -> np.ndarray:
        idx = (self.position + self.decimation * np.arange(n)) % self.direct.shape[0]
        self.position = int((self.position + self.decimation * n) % self.direct.shape[0])
        return (self.sigma * self.direct[idx]).astype(np.float32)

    def sample_batch(self, n_envs: int, n_steps: int) -> np.ndarray:
        return self.sample(n_envs * n_steps).reshape(n_envs, n_steps).T.copy()


def make(kind: str, sigma: float, song_file: str | None = None, seed: int = 0):
    if kind == "gaussian":
        return Gaussian(sigma, seed)
    if kind == "song":
        if song_file is None or song_file == "demo":
            return Song.demo(sigma, seed=seed + 1)
        if str(song_file).endswith(".bin"):
            return Song.from_bin(song_file, sigma)
        return Song.from_audio(song_file, sigma)
    raise ValueError(f"unknown exploration {kind!r}")


def sigma_schedule(sigma0: float, sigma_final: float, progress: float) -> float:
    """Geometric interpolation, progress in [0, 1]."""
    progress = float(np.clip(progress, 0.0, 1.0))
    if sigma0 <= 0 or sigma_final <= 0:
        return sigma0 + (sigma_final - sigma0) * progress
    return float(sigma0 * (sigma_final / sigma0) ** progress)
