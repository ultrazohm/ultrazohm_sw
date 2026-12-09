"""Converter of audio files into the song catalog of the firmware music player."""

import json
import sys
from pathlib import Path

import numpy as np
import pytest

sys.path.insert(0, str(Path(__file__).with_name("music")))
import convert_music as music  # noqa: E402

RATE = music.SAMPLE_RATE_HZ


def tone(frequency_hz, seconds=2.0, amplitude=0.5):
    time = np.arange(int(seconds * RATE)) / RATE
    return amplitude * np.sin(2 * np.pi * frequency_hz * time)


def test_quadrature_shifts_every_frequency_by_a_quarter_period():
    time = np.arange(2 * RATE) / RATE
    for frequency in (200.0, 1000.0, 3500.0):
        shifted = music.quadrature(np.sin(2 * np.pi * frequency * time))
        np.testing.assert_allclose(shifted, -np.cos(2 * np.pi * frequency * time), atol=1e-9)
    # Two tones at once: each one is shifted on its own.
    mixed = music.quadrature(tone(300.0) + tone(700.0))
    expected = -0.5 * (np.cos(2 * np.pi * 300.0 * time) + np.cos(2 * np.pi * 700.0 * time))
    np.testing.assert_allclose(mixed, expected, atol=1e-9)


def test_frames_are_a_rotating_vector_with_uncorrelated_channels_at_full_scale():
    pcm = music.frames(tone(440.0))
    assert pcm.dtype == np.int16 and pcm.shape == (2 * RATE, 2)
    length = np.hypot(pcm[:, 0].astype(float), pcm[:, 1].astype(float))
    # A steady tone is a vector of constant length: the amplitude of the exploration signal.
    np.testing.assert_allclose(length, music.FULL_SCALE, atol=2)
    assert abs(np.corrcoef(pcm[:, 0], pcm[:, 1])[0, 1]) < 1e-3


def test_frames_limit_single_peaks_instead_of_weakening_the_song():
    samples = tone(440.0, amplitude=0.1)
    samples[5000:5010] = 1.0
    pcm = music.frames(samples)
    length = np.hypot(pcm[:, 0].astype(float), pcm[:, 1].astype(float))
    assert length.max() <= music.FULL_SCALE + 2
    # The tone stays near full scale although the peak is ten times as large; scaled to the
    # peak it would be at a tenth.
    assert np.median(length) > 0.7 * music.FULL_SCALE


@pytest.mark.parametrize("samples, message", [
    (np.zeros(RATE // 2), "at least one second"),
    (np.zeros(2 * RATE), "silent"),
    (np.zeros(int(music.MAX_SECONDS * RATE) + 1), "at most"),
])
def test_frames_refuse_unusable_songs(samples, message):
    with pytest.raises(ValueError, match=message):
        music.frames(samples)


def test_current_estimate_follows_the_impedance_of_the_machine():
    for frequency in (200.0, 2000.0):
        peak_A, rms_A = music.current_estimate(music.frames(tone(frequency)), sigma=0.06)
        impedance = np.hypot(music.RESISTANCE_OHM, 2 * np.pi * frequency * music.INDUCTANCE_H)
        assert peak_A == pytest.approx(0.06 * music.U_MAX_V / impedance, rel=0.02)
        assert rms_A == pytest.approx(peak_A / np.sqrt(2), rel=0.02)


def test_demo_song_is_generated_without_an_audio_file(tmp_path):
    samples = music.demo_song(seconds=3.0)
    assert samples.size == 3 * RATE and np.abs(samples).max() > 0.1
    music.write_wav(tmp_path / "audio" / "demo.wav", samples)
    assert (tmp_path / "audio" / "demo.wav").stat().st_size == 44 + 2 * samples.size


def test_directory_gives_every_audio_file_with_its_name_as_id(tmp_path):
    for name in ("b_song.mp3", "A-Song.WAV", "notes.txt", "c.flac"):
        (tmp_path / name).write_bytes(b"x")
    entries = music.load_directory(tmp_path)
    # In the order of the file names; other files are left out.
    assert [(e["id"], e["source"].name) for e in entries] == [
        ("A-Song", "A-Song.WAV"), ("b_song", "b_song.mp3"), ("c", "c.flac")]
    # Two files that only differ in the extension would get the same id.
    (tmp_path / "c.mp3").write_bytes(b"x")
    with pytest.raises(SystemExit, match="twice"):
        music.load_directory(tmp_path)
    with pytest.raises(SystemExit, match="No audio files"):
        music.load_directory(tmp_path / "missing")


def test_manifest_is_checked(tmp_path):
    (tmp_path / "a.wav").write_bytes(b"x")

    def manifest(songs):
        path = tmp_path / "songs.json"
        path.write_text(json.dumps({"songs": songs}))
        return path

    entries = music.load_manifest(manifest([{"id": "a_1", "path": "a.wav"}]))
    assert entries[0]["source"] == (tmp_path / "a.wav").resolve()
    for songs in ([], [{"id": "with space", "path": "a.wav"}], [{"id": "A", "path": "missing.wav"}],
                  [{"id": "A", "path": "a.wav"}, {"id": "a", "path": "a.wav"}]):
        with pytest.raises(SystemExit):
            music.load_manifest(manifest(songs))


def test_convert_writes_the_song_data_and_its_description(tmp_path, monkeypatch):
    sources = {"first": tone(300.0, seconds=1.0), "second": tone(900.0, seconds=1.5)}
    monkeypatch.setattr(music, "decode", lambda path, start_s=0.0, duration_s=None: sources[path])
    (tmp_path / "uz_music_song_data_7.bin").write_bytes(b"old")
    entries = [{"id": "first", "title": "One", "source": "first"}, {"id": "second", "source": "second"}]
    description = music.convert(entries, tmp_path)
    assert [(s["index"], s["id"], s["frames"], s["title"]) for s in description] == [
        (0, "first", RATE, "One"), (1, "second", 15000, "second")]
    assert json.loads((tmp_path / "uz_music_song_data.json").read_text())["songs"] == description
    # The table of the songs in C; the samples are declared, not defined.
    table = (tmp_path / "uz_music_song_data.inc").read_text()
    assert "#define UZ_MUSIC_SONG_COUNT 2U" in table
    assert f"extern const int16_t uz_music_song_0[{2 * RATE}];" in table
    assert "{.samples = uz_music_song_1, .frames = 15000U, .channels = 2U}," in table
    # The samples as interleaved little-endian int16, linked by the assembler file.
    data = np.frombuffer((tmp_path / "uz_music_song_data_0.bin").read_bytes(), dtype="<i2")
    np.testing.assert_array_equal(data, music.frames(sources["first"]).reshape(-1))
    assembler = (tmp_path / "uz_music_song_data.S").read_text()
    for number in (0, 1):
        assert f".global uz_music_song_{number}" in assembler
        assert f'.incbin "{(tmp_path / f"uz_music_song_data_{number}.bin").resolve()}"' in assembler
    # Data of an earlier conversion is removed.
    assert not (tmp_path / "uz_music_song_data_7.bin").exists()


def test_ffmpeg_decodes_band_limited_mono_at_the_control_rate(tmp_path):
    pytest.importorskip("shutil")
    import shutil

    if shutil.which("ffmpeg") is None:
        pytest.skip("ffmpeg is not installed")
    # 50 Hz is below the high-pass, 1 kHz passes.
    music.write_wav(tmp_path / "in.wav", tone(50.0, seconds=3.0) + tone(1000.0, seconds=3.0))
    samples = music.decode(tmp_path / "in.wav", start_s=0.5, duration_s=2.0)
    assert samples.size == 2 * RATE
    spectrum = np.abs(np.fft.rfft(samples[RATE // 2:RATE // 2 + RATE]))
    assert spectrum[50] < 0.05 * spectrum[1000]
