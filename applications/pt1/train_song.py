#!/usr/bin/env python3
"""Train with a song from a link or a file as exploration signal, loaded into the board at runtime.

    python train_song.py --url URL --name my_song --episodes 10 --output artifacts/bench/RUN --flash

1. Download (only with --url): yt-dlp extracts the audio track as music/audio/NAME.mp3

       uvx --python 3.12 --from "yt-dlp[default]" yt-dlp -f bestaudio -x --audio-format mp3 \\
           -o "music/audio/NAME.%(ext)s" URL

   A file that is already there is used as it is (--redownload replaces it). Use it only for
   audio that you are allowed to download.
2. Conversion to what the music player of the UltraZohm plays (music/convert_music.py): 10 kHz,
   mono, high-pass 180 Hz, low-pass 4 kHz, level normalization, quadrature channel. The song
   must fit the song memory of the board (about 14 minutes).
3. --episodes N: the song is divided into N episodes of equal length, so that the training
   plays it exactly once. They are distributed over --passes (reference range +/-0.5 A in the
   first pass, growing by 0.5 A per pass).
4. train_pt1_live.py with --exploration song --song-file, which loads the song into the board
   through the block transfer (CRC-32 checked on the R5) before the first episode.

Options that this script does not know are passed on to train_pt1_live.py and override the
defaults below, e.g. --noise-sigma 0.2 or --sweep-speeds=-300,0,300. Without --output the run
is written to artifacts/bench/song_NAME_DATE_TIME.
"""
import argparse
import subprocess
import sys
from pathlib import Path

import block_transfer

HERE = Path(__file__).resolve().parent
AUDIO = HERE / "music" / "audio"
SAMPLE_RATE_HZ = block_transfer.SAMPLE_RATE_HZ
# UZ_ACTOR_PMSM_SONG_EPISODE_MIN_S and _MAX_S.
EPISODE_SECONDS = (1.0, 600.0)
# The free-shaft training that ran on the bench with a song (F3_real_free_shaft_wham3).
TRAINER_DEFAULTS = [
    "--algorithm", "pmsm_ddpg", "--plant", "real", "--mode", "sweep", "--free-shaft",
    "--actor-output-zero", "--integrator-gain", "1e-4", "--warmup-episodes", "0",
    "--sweep-speeds=300", "--noise-sigma", "0.3", "--noise-final", "0.3",
    "--weight-upload", "block",
]


def download_command(url, name, audio=AUDIO):
    """The yt-dlp call that writes audio/NAME.mp3."""
    return ["uvx", "--python", "3.12", "--from", "yt-dlp[default]", "yt-dlp", "-f", "bestaudio",
            "-x", "--audio-format", "mp3", "-o", str(audio / f"{name}.%(ext)s"), url]


def download(url, name, audio=AUDIO, redownload=False):
    """Download the audio track of the link as audio/NAME.mp3 and return the path."""
    target = audio / f"{name}.mp3"
    if target.is_file() and not redownload:
        print(f"Using {target} (already there; --redownload replaces it)", flush=True)
        return target
    audio.mkdir(parents=True, exist_ok=True)
    target.unlink(missing_ok=True)
    try:
        subprocess.run(download_command(url, name, audio), check=True)
    except FileNotFoundError as error:
        raise SystemExit("uvx is not installed (https://docs.astral.sh/uv/)") from error
    except subprocess.CalledProcessError as error:
        raise SystemExit(f"Download failed (yt-dlp exit code {error.returncode})") from error
    if not target.is_file():
        raise SystemExit(f"yt-dlp did not write {target}")
    return target


def episode_plan(frames, episodes, passes):
    """Split a song of this many frames into equal episodes.

    Returns (episode_seconds, episodes_per_pass, unplayed_frames). The episode length is a
    whole number of control steps, so up to episodes - 1 frames at the end are not played."""
    if episodes < 1 or passes < 1:
        raise ValueError("--episodes and --passes must be at least 1")
    if episodes % passes != 0:
        raise ValueError(f"--episodes {episodes} cannot be divided into {passes} passes of equal "
                         "length; choose a multiple")
    limit = block_transfer.max_song_frames()
    if frames > limit:
        raise ValueError(
            f"The song is {frames / SAMPLE_RATE_HZ:.1f} s long, the board holds at most "
            f"{limit / SAMPLE_RATE_HZ:.1f} s; cut it with --start and --duration")
    steps = frames // episodes
    seconds = steps / SAMPLE_RATE_HZ
    low, high = EPISODE_SECONDS
    if not low <= seconds <= high:
        raise ValueError(
            f"{episodes} episodes of a {frames / SAMPLE_RATE_HZ:.1f} s song are {seconds:.2f} s "
            f"each; an episode has to be {low:g} to {high:g} s long")
    return seconds, episodes // passes, frames - steps * episodes


def default_output(song, now=None):
    """Run directory for a call without --output: artifacts/bench/song_NAME_DATE_TIME."""
    from datetime import datetime

    stamp = (now or datetime.now()).strftime("%Y%m%d_%H%M%S")
    return HERE.parents[1] / "artifacts" / "bench" / f"song_{Path(song).stem}_{stamp}"


def trainer_arguments(song, seconds, per_pass, passes, extra):
    """Arguments of train_pt1_live.py: the defaults, the song, then what the user added.
    Without --output among them, the run goes to default_output()."""
    extra = list(extra)
    if not any(option == "--output" or option.startswith("--output=") for option in extra):
        extra += ["--output", str(default_output(song))]
    return [*TRAINER_DEFAULTS, "--exploration", "song", "--song-file", str(song),
            "--episode-seconds", f"{seconds:.4f}", "--passes", str(passes),
            "--free-shaft-episodes", str(per_pass), *extra]


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0], epilog=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--url", help="link that yt-dlp downloads the audio track of")
    source.add_argument("--file", type=Path, help="audio file to use instead of a download")
    parser.add_argument("--name", help="with --url: name of the song, the file becomes "
                        "music/audio/NAME.mp3 (required with --url)")
    parser.add_argument("--redownload", action="store_true",
                        help="with --url: download again if the file is already there")
    parser.add_argument("--start", type=float, default=0.0, metavar="SECONDS",
                        help="use the song from this time on (default: 0)")
    parser.add_argument("--duration", type=float, metavar="SECONDS",
                        help="use this much of the song (default: to its end)")
    parser.add_argument("--episodes", type=int, required=True,
                        help="number of training episodes that the song is divided into")
    parser.add_argument("--passes", type=int, default=2,
                        help="passes that the episodes are distributed over; the reference range "
                        "grows by 0.5 A per pass (default: 2)")
    parser.add_argument("--dry-run", action="store_true",
                        help="download, convert and print the training command without running it")
    args, extra = parser.parse_known_args(argv)
    if args.url is not None and not args.name:
        parser.error("--url needs --name")
    if args.file is not None and not args.file.is_file():
        parser.error(f"--file {args.file} does not exist")

    song = download(args.url, args.name, redownload=args.redownload) if args.url else args.file
    song = song.resolve()
    if args.start or args.duration is not None:
        # The trainer loads a whole file: cut the part out first.
        part = song.with_name(f"{song.stem}_part.wav")
        cut = ["ffmpeg", "-v", "error", "-nostdin", "-y", "-ss", f"{args.start:g}", "-i", str(song)]
        if args.duration is not None:
            cut += ["-t", f"{args.duration:g}"]
        subprocess.run([*cut, str(part)], check=True)
        song = part
    print(f"Converting {song.name} for the music player ...", flush=True)
    pcm = block_transfer.load_song(song)
    try:
        seconds, per_pass, unplayed = episode_plan(pcm.shape[0], args.episodes, args.passes)
        megabytes = len(block_transfer.song_payload(pcm)) / 1e6
    except ValueError as error:
        raise SystemExit(str(error)) from error
    print(f"{song.name}: {pcm.shape[0] / SAMPLE_RATE_HZ:.2f} s, {megabytes:.1f} MB on the board "
          f"(limit {block_transfer.max_song_frames() / SAMPLE_RATE_HZ:.0f} s). {args.episodes} "
          f"episodes of {seconds:.4f} s in {args.passes} pass(es) of {per_pass}; "
          f"{unplayed / SAMPLE_RATE_HZ * 1000:.1f} ms at the end are not played.", flush=True)
    command = [sys.executable, str(HERE / "train_pt1_live.py"),
               *trainer_arguments(song, seconds, per_pass, args.passes, extra)]
    print("Training command:\n  " + " ".join(command), flush=True)
    if args.dry_run:
        return 0
    return subprocess.run(command, check=False).returncode


if __name__ == "__main__":
    raise SystemExit(main())
