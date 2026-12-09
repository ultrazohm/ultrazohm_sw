#!/usr/bin/env python3
"""Convert audio files into the songs of the firmware music player (uz_music_player).

Converts every audio file of the directory music/audio with ffmpeg to 10 kHz mono, adds the
quadrature channel and writes into vitis/software/Baremetal/src/uz/uz_music_player/

    uz_music_song_data_N.bin   samples of song N
    uz_music_song_data.S       links the samples into the firmware
    uz_music_song_data.inc     table of the songs (C)
    uz_music_song_data.json    description for the trainer

Set UZ_MUSIC_SONGS_GENERATED to 1U in uz_global_configuration.h to compile the songs into the
firmware. The id of a song is the name of its file without the extension; the trainer selects
it with --song ID. Use only audio that you are allowed to use; neither the sources nor the
generated files belong into the repository.

    python convert_music.py                   # all files of music/audio
    python convert_music.py --demo            # add a synthetic demo song first
    python convert_music.py --manifest songs.json
    python convert_music.py --remove          # take the songs out of the firmware again

A manifest lists the songs instead (paths relative to it), e.g. to use a part of a file:

    {"songs": [{"id": "intro", "path": "audio/my_song.mp3", "start_s": 12.0, "duration_s": 60.0}]}
"""
import argparse
import json
import re
import subprocess
import wave
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[3]
OUTPUT = ROOT / "vitis/software/Baremetal/src/uz/uz_music_player"
DATA_NAME = "uz_music_song_data"
SAMPLE_RATE_HZ = 10_000  # PMSM_DDPG_CONTROL_FREQUENCY_HZ: one frame per control interval
# Below the corner frequency R / (2 pi L) of the machine (46 Hz for the AM8141) the current is
# the voltage over the resistance; bass at exploration amplitude would trip the overcurrent
# limit. The lowest note of the Jingle Bells exploration is 196 Hz.
HIGH_PASS_HZ = 180.0
LOW_PASS_HZ = 4000.0  # below the Nyquist frequency of 5 kHz
FULL_SCALE = 32767
# Machine and action range of the actor (pmsm_ddpg_config.h), for the current estimate.
RESISTANCE_OHM = 0.51
INDUCTANCE_H = 1.75e-3
U_MAX_V = 48.0 / np.sqrt(3.0)
REPORT_SIGMA = 0.06
MAX_SECONDS = 600.0


def decode(path, start_s=0.0, duration_s=None):
    """Mono, band-limited, level-normalized samples of an audio file as float64 in -1..1."""
    command = ["ffmpeg", "-v", "error", "-nostdin"]
    if start_s:
        command += ["-ss", f"{start_s:g}"]
    command += ["-i", str(path)]
    if duration_s is not None:
        command += ["-t", f"{duration_s:g}"]
    filters = f"highpass=f={HIGH_PASS_HZ:g},highpass=f={HIGH_PASS_HZ:g},lowpass=f={LOW_PASS_HZ:g},dynaudnorm"
    command += ["-vn", "-ac", "1", "-ar", str(SAMPLE_RATE_HZ), "-af", filters, "-f", "s16le", "-"]
    try:
        result = subprocess.run(command, capture_output=True, check=False)
    except FileNotFoundError as error:
        raise SystemExit("ffmpeg is not installed") from error
    if result.returncode != 0:
        raise SystemExit(f"ffmpeg failed for {path}: {result.stderr.decode(errors='replace').strip()}")
    return np.frombuffer(result.stdout, dtype="<i2").astype(np.float64) / 32768.0


def quadrature(samples):
    """The samples with every frequency shifted by a quarter period (Hilbert transform)."""
    count = samples.size
    spectrum = np.fft.rfft(samples)
    # Multiplying the positive frequencies by -j delays each of them by 90 degrees.
    spectrum *= -1j
    spectrum[0] = 0.0
    if count % 2 == 0:
        spectrum[-1] = 0.0
    return np.fft.irfft(spectrum, count)


# The loudest 0.5 % of the frames are limited to full scale, so that single peaks do not make
# the rest of the song a weak exploration signal.
FULL_SCALE_PERCENTILE = 99.5


def frames(samples):
    """Interleaved int16 frames (direct, quadrature). The vector of the two channels has full
    scale at the FULL_SCALE_PERCENTILE of its length; longer vectors are shortened to it."""
    if samples.size < SAMPLE_RATE_HZ:
        raise ValueError("a song needs at least one second of audio")
    if samples.size > MAX_SECONDS * SAMPLE_RATE_HZ:
        raise ValueError(f"a song may be at most {MAX_SECONDS:g} s long; use start_s and duration_s")
    pair = np.column_stack((samples, quadrature(samples)))
    length = np.hypot(pair[:, 0], pair[:, 1])
    scale = float(np.percentile(length, FULL_SCALE_PERCENTILE))
    if scale <= 0.0:
        raise ValueError("the song is silent")
    pair = pair / scale / np.maximum(length / scale, 1.0)[:, None]
    return np.round(pair * FULL_SCALE).astype(np.int16)


def current_estimate(pcm, sigma=REPORT_SIGMA):
    """Peak and RMS d-axis current in A at standstill if the direct channel is applied with
    the amplitude sigma, through the resistance and inductance of the machine."""
    voltage = pcm[:, 0].astype(np.float64) / FULL_SCALE * sigma * U_MAX_V
    frequency = np.fft.rfftfreq(voltage.size, 1.0 / SAMPLE_RATE_HZ)
    current = np.fft.irfft(np.fft.rfft(voltage) / (RESISTANCE_OHM + 2j * np.pi * frequency * INDUCTANCE_H),
                           voltage.size)
    return float(np.abs(current).max()), float(np.sqrt(np.mean(current ** 2)))


def demo_song(seconds=20.0):
    """A synthetic song: a rising and falling two-voice arpeggio. No audio file is needed."""
    notes = np.array([220.0, 277.18, 329.63, 440.0, 554.37, 659.25, 880.0, 659.25, 554.37, 440.0,
                      329.63, 277.18])
    note_s = 0.25
    time = np.arange(int(seconds * SAMPLE_RATE_HZ)) / SAMPLE_RATE_HZ
    index = (time // note_s).astype(int)
    lead = notes[index % notes.size]
    bass = notes[(index // 4 * 3) % notes.size] / 2.0
    in_note = (time % note_s) / note_s
    envelope = np.minimum(in_note / 0.05, 1.0) * np.exp(-3.0 * in_note)
    phase_lead = 2 * np.pi * np.cumsum(lead) / SAMPLE_RATE_HZ
    phase_bass = 2 * np.pi * np.cumsum(bass) / SAMPLE_RATE_HZ
    return envelope * (0.6 * np.sin(phase_lead) + 0.25 * np.sin(2 * phase_lead)) + 0.3 * np.sin(phase_bass)


def write_wav(path, samples):
    path.parent.mkdir(parents=True, exist_ok=True)
    scaled = np.round(samples / np.abs(samples).max() * 0.9 * FULL_SCALE).astype("<i2")
    with wave.open(str(path), "wb") as file:
        file.setnchannels(1)
        file.setsampwidth(2)
        file.setframerate(SAMPLE_RATE_HZ)
        file.writeframes(scaled.tobytes())


def c_source(songs):
    """Text of uz_music_song_data.inc for [(entry, pcm), ...]: the table of the songs. Their
    samples are linked from the assembler file."""
    lines = ["/* Generated by applications/pt1/music/convert_music.py. Do not edit, do not commit. */",
             f"#define UZ_MUSIC_SONG_COUNT {len(songs)}U", ""]
    for number, (entry, pcm) in enumerate(songs):
        lines.append(f"/* {entry['id']}: {pcm.shape[0]} frames of (direct, quadrature) at {SAMPLE_RATE_HZ} Hz */")
        lines.append(f"extern const int16_t uz_music_song_{number}[{pcm.size}];")
    lines.append("")
    lines.append("static const struct uz_music_player_song uz_music_songs[UZ_MUSIC_SONG_COUNT] = {")
    for number, (_, pcm) in enumerate(songs):
        lines.append(f"    {{.samples = uz_music_song_{number}, .frames = {pcm.shape[0]}U, .channels = 2U}},")
    lines.append("};")
    return "\n".join(lines) + "\n"


def assembler_source(songs, output):
    """Text of uz_music_song_data.S: every song as binary file in the read-only data. A C
    array of this size would take the compiler minutes; the assembler copies the file."""
    lines = ["/* Generated by applications/pt1/music/convert_music.py. Do not edit, do not commit. */",
             '    .section .rodata.uz_music_songs, "a", %progbits']
    for number, _ in enumerate(songs):
        name = f"uz_music_song_{number}"
        # Absolute path: the assembler does not search the directory of this file.
        lines += ["    .balign 4", f"    .global {name}", f"    .type {name}, %object", f"{name}:",
                  f'    .incbin "{(output / (DATA_NAME + f"_{number}.bin")).resolve()}"',
                  f"    .size {name}, . - {name}"]
    return "\n".join(lines) + "\n"


AUDIO_SUFFIXES = (".mp3", ".wav", ".flac", ".ogg", ".m4a", ".mp4", ".webm", ".aac", ".opus")


def check_ids(entries):
    seen = set()
    for entry in entries:
        if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.-]*", entry.get("id", "")):
            raise SystemExit(f"Song id {entry.get('id')!r}: use letters, digits, '_', '-' and '.'")
        if entry["id"].lower() in seen:
            raise SystemExit(f"Song id {entry['id']} is used twice")
        seen.add(entry["id"].lower())


def load_directory(path):
    """Every audio file of the directory, in the order of the names; the id of a song is the
    name of its file without the extension."""
    files = sorted(file for file in path.iterdir() if file.suffix.lower() in AUDIO_SUFFIXES) if path.is_dir() else []
    if not files:
        raise SystemExit(f"No audio files in {path}")
    entries = [{"id": file.stem, "title": file.stem, "source": file.resolve()} for file in files]
    check_ids(entries)
    return entries


def load_manifest(path):
    entries = json.loads(path.read_text())["songs"]
    if not entries:
        raise SystemExit(f"{path} lists no songs")
    check_ids(entries)
    for entry in entries:
        source = (path.parent / entry["path"]).resolve()
        if not source.is_file():
            raise SystemExit(f"{entry['id']}: {source} does not exist")
        entry["source"] = source
    return entries


def convert(entries, output=OUTPUT):
    """Convert the songs and write their data and its description."""
    output.mkdir(parents=True, exist_ok=True)
    for old in output.glob(f"{DATA_NAME}*"):
        old.unlink()
    songs, description = [], []
    for index, entry in enumerate(entries):
        pcm = frames(decode(entry["source"], entry.get("start_s", 0.0), entry.get("duration_s")))
        peak_A, rms_A = current_estimate(pcm)
        songs.append((entry, pcm))
        (output / f"{DATA_NAME}_{index}.bin").write_bytes(pcm.astype("<i2").tobytes())
        description.append({"index": index, "id": entry["id"], "title": entry.get("title", entry["id"]),
                            "frames": int(pcm.shape[0]), "channels": 2,
                            "seconds": pcm.shape[0] / SAMPLE_RATE_HZ})
        megabytes = pcm.size * 2 / 1e6
        print(f"{index}: {entry['id']}, {pcm.shape[0] / SAMPLE_RATE_HZ:.1f} s, {megabytes:.1f} MB in the "
              f"firmware; d-axis current at sigma {REPORT_SIGMA:g} and standstill: peak {peak_A:.2f} A, "
              f"rms {rms_A:.2f} A", flush=True)
    (output / f"{DATA_NAME}.inc").write_text(c_source(songs))
    (output / f"{DATA_NAME}.S").write_text(assembler_source(songs, output))
    (output / f"{DATA_NAME}.json").write_text(json.dumps(
        {"sample_rate_hz": SAMPLE_RATE_HZ, "songs": description}, indent=2) + "\n")
    total = sum(pcm.size * 2 for _, pcm in songs) / 1e6
    print(f"Wrote {len(songs)} songs, {total:.1f} MB, to {output} ({DATA_NAME}.inc, .S, .json and _N.bin).")
    print("Set UZ_MUSIC_SONGS_GENERATED to 1U in uz_global_configuration.h, then build and flash.")
    return description


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    here = Path(__file__).parent
    parser.add_argument("--audio", type=Path, default=here / "audio",
                        help="directory with the songs of this build: every audio file in it, the id of "
                        "a song is its file name without extension (default: audio next to this file)")
    parser.add_argument("--manifest", type=Path,
                        help="instead of --audio: manifest that lists the songs, e.g. to use a part of "
                        "a file (start_s, duration_s)")
    parser.add_argument("--demo", action="store_true",
                        help="write demo.wav (synthetic) into the audio directory first")
    parser.add_argument("--remove", action="store_true",
                        help="remove the generated song data from the firmware sources instead of "
                        "converting; set UZ_MUSIC_SONGS_GENERATED back to 0U with it")
    parser.add_argument("--output", type=Path, default=OUTPUT, help=argparse.SUPPRESS)
    args = parser.parse_args(argv)
    if args.remove:
        removed = sorted(args.output.glob(f"{DATA_NAME}*"))
        for file in removed:
            file.unlink()
        print(f"Removed {len(removed)} generated files from {args.output}.")
        print("Set UZ_MUSIC_SONGS_GENERATED to 0U in uz_global_configuration.h: the firmware then "
              "has no baked songs.")
        return
    if args.demo:
        write_wav(args.audio / "demo.wav", demo_song())
        print(f"Demo song: {args.audio / 'demo.wav'}")
    if args.manifest is not None:
        if not args.manifest.is_file():
            raise SystemExit(f"{args.manifest} does not exist; see --help for its format")
        entries = load_manifest(args.manifest)
    else:
        entries = load_directory(args.audio)
    convert(entries, args.output)


if __name__ == "__main__":
    main()
