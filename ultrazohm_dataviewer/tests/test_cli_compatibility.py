"""Run before replacing the locked CLI with a locally built wheel in CI."""

import json
import platform
import re
import subprocess
import sys
from pathlib import Path

import pytest


def test_cli_supports_repository_configuration():
    supported = (sys.platform == "linux" and platform.machine() == "x86_64") or (
        sys.platform == "win32" and platform.machine() == "AMD64"
    )
    if not supported:
        pytest.skip("Published CLI wheels are unavailable on this platform")
    __import__(
        "ultrazohm_cli"
    )  # Missing/broken native wheels must fail on supported platforms.
    root = Path(__file__).resolve().parents[2]
    results = {}
    for command in ("channel-mapping", "profile"):
        result = subprocess.run(
            [sys.executable, "-m", "ultrazohm_cli", command, "--repo", str(root)],
            capture_output=True,
            text=True,
            encoding="utf-8",
            timeout=30,
        )
        assert result.returncode == 0, result.stderr
        results[command] = json.loads(result.stdout)
    mapping, profile = results["channel-mapping"], results["profile"]
    shared = (root / "vitis/software/shared/APU_RPU_shared.h").read_text()
    channels = int(re.search(r"#define\s+JS_CHANNELS\s+(\d+)", shared)[1])
    assert mapping["channels"] == channels
    assert profile["schema_version"] == 1
    assert set(profile["initial_channels"].values()) <= mapping["observables"].keys()
