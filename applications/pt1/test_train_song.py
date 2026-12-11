"""Wrapper that trains with a song from a link or a file."""

from pathlib import Path

import numpy as np
import pytest

import block_transfer
import train_song

RATE = train_song.SAMPLE_RATE_HZ


def test_download_command_is_the_yt_dlp_call_for_an_mp3(tmp_path):
    command = train_song.download_command("https://example.org/watch?v=abc", "my_song", tmp_path)
    assert command == [
        "uvx", "--python", "3.12", "--from", "yt-dlp[default]", "yt-dlp", "-f", "bestaudio", "-x",
        "--audio-format", "mp3", "-o", str(tmp_path / "my_song.%(ext)s"),
        "https://example.org/watch?v=abc"]


def test_download_uses_a_file_that_is_there_and_reports_a_failed_download(tmp_path, monkeypatch):
    calls = []

    def run(command, check):
        calls.append(command)
        # yt-dlp writes the file that -o names, with the extension of the audio format.
        Path(command[command.index("-o") + 1].replace("%(ext)s", "mp3")).write_bytes(b"x")

    monkeypatch.setattr(train_song.subprocess, "run", run)
    (tmp_path / "old.mp3").write_bytes(b"x")
    assert train_song.download("url", "old", tmp_path) == tmp_path / "old.mp3"
    assert calls == []
    assert train_song.download("url", "new", tmp_path) == tmp_path / "new.mp3"
    assert train_song.download("url", "old", tmp_path, redownload=True) and len(calls) == 2
    # yt-dlp ran but wrote nothing.
    monkeypatch.setattr(train_song.subprocess, "run", lambda command, check: None)
    with pytest.raises(SystemExit, match="did not write"):
        train_song.download("url", "missing", tmp_path)


def test_episode_plan_divides_the_song_into_equal_episodes():
    # 278.3725 s in 10 episodes: whole control steps, 5 frames left over.
    seconds, per_pass, unplayed = train_song.episode_plan(2_783_725, 10, 2)
    assert (seconds, per_pass, unplayed) == (27.8372, 5, 5)
    assert round(seconds * RATE) * 10 + unplayed == 2_783_725
    assert train_song.episode_plan(600_000, 6, 3) == (10.0, 2, 0)
    assert train_song.episode_plan(600_000, 1, 1) == (60.0, 1, 0)


@pytest.mark.parametrize("frames, episodes, passes, message", [
    (600_000, 7, 2, "cannot be divided"),
    (600_000, 0, 1, "at least 1"),
    (600_000, 100, 1, "1 to 600 s"),          # 0.6 s per episode
    (7_000_000, 1, 1, "1 to 600 s"),          # 700 s in one episode
    (block_transfer.max_song_frames() + 1, 4, 2, "at most"),
])
def test_episode_plan_refuses_what_the_board_cannot_do(frames, episodes, passes, message):
    with pytest.raises(ValueError, match=message):
        train_song.episode_plan(frames, episodes, passes)


def test_longest_song_fits_the_song_memory_of_the_board():
    frames = block_transfer.max_song_frames()
    pcm = np.zeros((frames, 2), dtype=np.int16)
    assert len(block_transfer.song_payload(pcm)) <= block_transfer.SONG_AREA_BYTES
    assert 830 < frames / RATE < 840
    assert train_song.episode_plan(frames, 4, 2)[0] == pytest.approx(frames // 4 / RATE)


def test_trainer_arguments_put_the_users_options_last(tmp_path):
    arguments = train_song.trainer_arguments(tmp_path / "s.mp3", 27.8372, 5, 2,
                                             ["--noise-sigma", "0.1", "--flash"])
    # No --output given: a run directory named after the song and the time.
    assert arguments[-5:-2] == ["--noise-sigma", "0.1", "--flash"] and arguments[-2] == "--output"
    assert Path(arguments[-1]).parent.name == "bench" and Path(arguments[-1]).name.startswith("song_s_")
    given = train_song.trainer_arguments(tmp_path / "s.mp3", 27.8372, 5, 2, ["--output", "x"])
    assert given[-2:] == ["--output", "x"] and given.count("--output") == 1
    arguments = arguments[:-2]
    joined = " ".join(arguments)
    assert f"--exploration song --song-file {tmp_path / 's.mp3'} --episode-seconds 27.8372" in joined
    assert "--passes 2 --free-shaft-episodes 5" in joined and "--weight-upload block" in joined
    # The trainer accepts them: the last value of an option wins.
    from train_pt1_live import parse_args

    (tmp_path / "s.mp3").write_bytes(b"x")
    parsed = parse_args(arguments[:-1])
    assert (parsed.noise_sigma, parsed.episode_seconds, parsed.passes, parsed.free_shaft) == (
        0.1, 27.8372, 2, True)
    assert parsed.speed_schedule == (0.0,) * 5 and parsed.song_file == tmp_path / "s.mp3"
