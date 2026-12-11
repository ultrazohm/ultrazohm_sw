"""Load pendulum_params.json, the single source of truth of the bench."""

from __future__ import annotations

import hashlib
import json
from pathlib import Path

APP_DIR = Path(__file__).resolve().parents[1]
PARAMS_PATH = APP_DIR / "pendulum_params.json"
MODEL_PATH = APP_DIR / "model" / "cartpole.xml"


def load(path: str | Path | None = None) -> dict:
    """Return the parameter dictionary (keys: mechanics, motor, encoders, timing, limits, ...)."""
    with open(path or PARAMS_PATH, encoding="utf-8") as handle:
        return json.load(handle)


def params_hash(P: dict) -> str:
    """Short hash of the parameters, stored in checkpoints to detect mismatching contracts."""
    text = json.dumps(P, sort_keys=True).encode()
    return hashlib.sha256(text).hexdigest()[:16]


def force_per_amp(P: dict, kt: float | None = None) -> float:
    """Belt force per phase-current ampere: F = kt * iq * 2 / d."""
    kt = P["motor"]["kt_Nm_per_A"] if kt is None else kt
    return kt * 2.0 / P["mechanics"]["pulley_diameter_m"]
