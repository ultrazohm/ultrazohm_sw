"""Firmware mirror of pendulum_params.json: every define tagged `/* json: <path> */` in
vitis/software/Baremetal/src/uz/uz_pendulum/uz_pendulum_params.h must equal the JSON value."""

import json
import re
from pathlib import Path

import pytest

REPO = Path(__file__).resolve().parents[3]
JSON_PATH = REPO / "applications" / "pendulum" / "pendulum_params.json"
HEADER = REPO / "vitis" / "software" / "Baremetal" / "src" / "uz" / "uz_pendulum" / "uz_pendulum_params.h"

DEFINE = re.compile(r"^#define\s+(\w+)\s+([-+0-9.eE]+)[fU]?\s*/\*\s*json:\s*([\w.\[\]]+)\s*\*/", re.MULTILINE)


def lookup(document, path):
    value = document
    for part in re.findall(r"[^.\[\]]+|\[\d+\]", path):
        value = value[int(part[1:-1])] if part.startswith("[") else value[part]
    return value


def tagged_defines():
    return DEFINE.findall(HEADER.read_text(encoding="utf-8"))


def test_header_has_tagged_defines():
    assert len(tagged_defines()) >= 30


@pytest.mark.parametrize("name,value,path", tagged_defines())
def test_define_matches_json(name, value, path):
    document = json.loads(JSON_PATH.read_text(encoding="utf-8"))
    expected = float(lookup(document, path))
    assert float(value) == pytest.approx(expected, rel=1e-6, abs=1e-9), f"{name} ({path})"
