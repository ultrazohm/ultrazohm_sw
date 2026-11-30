import pytest

from ultrazohm_uzlib.pmsm import flux_map


def test_relative_path_resolves_from_working_directory(tmp_path, monkeypatch):
    (tmp_path / "data.csv").write_text("x\n", encoding="utf-8")
    monkeypatch.chdir(tmp_path)
    assert flux_map.resolve_csv_path("data.csv") == tmp_path / "data.csv"


def test_absolute_path_is_used_as_given(tmp_path, monkeypatch):
    local = tmp_path / "data.csv"
    local.write_text("x\n", encoding="utf-8")
    monkeypatch.chdir(tmp_path.parent)
    assert flux_map.resolve_csv_path(local) == local


def test_missing_file_is_not_searched_elsewhere(tmp_path, monkeypatch):
    # The package is independent of any checkout: no fallback location exists.
    monkeypatch.chdir(tmp_path)
    with pytest.raises(FileNotFoundError, match="Could not locate CSV file"):
        flux_map.resolve_csv_path("docs/source/software/control/uz_pmsm/missing.csv")


def test_directory_is_not_a_csv_file(tmp_path):
    directory = tmp_path / "data.csv"
    directory.mkdir()
    with pytest.raises(FileNotFoundError):
        flux_map.resolve_csv_path(directory)
