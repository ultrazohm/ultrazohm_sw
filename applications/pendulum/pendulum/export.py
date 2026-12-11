"""Export the actor for the firmware (uz_nn / uz_exported_actor), CONTRACT.md section 3.

Layout (identical to uz_nn_layer_ff: output = input(1 x in) @ W(in x out) + b, row-major):

* ``layerN_weights.csv``: W[in, out].flatten() (row-major, i.e. all outputs of input 0 first),
  one comma-separated line of float32 values ("%.9g").
* ``layerN_bias.csv``: b[out].
* ``block_payload``: little-endian float32, per layer the weights then the biases, layer 1 first
  (same as applications/pt1/block_transfer.parameters_payload). For 6-64-64-1 this is
  6*64+64 + 64*64+64 + 64*1+1 = 4673 floats = 18692 bytes; block-transfer target 4.
* activations: ReLU, ReLU, tanh.
"""

from __future__ import annotations

import json
import re
from pathlib import Path

import numpy as np

ACTIVATIONS = ("relu", "relu", "tanh")


def actor_layers(agent_or_layers) -> list[tuple[np.ndarray, np.ndarray]]:
    layers = getattr(agent_or_layers, "actor_params", agent_or_layers)
    return [(np.asarray(W, np.float32), np.asarray(b, np.float32)) for W, b in layers]


def write_csv(agent_or_layers, directory) -> list[Path]:
    directory = Path(directory)
    directory.mkdir(parents=True, exist_ok=True)
    written = []
    layers = actor_layers(agent_or_layers)
    for i, (W, b) in enumerate(layers, start=1):
        for kind, values in (("weights", W.reshape(-1)), ("bias", b.reshape(-1))):
            path = directory / f"layer{i}_{kind}.csv"
            path.write_text(",".join(f"{v:.9g}" for v in values) + "\n")
            written.append(path)
    manifest = {
        "network": "pendulum_actor",
        "layers": [{"inputs": int(W.shape[0]), "neurons": int(W.shape[1]), "activation": act}
                   for (W, _), act in zip(layers, ACTIVATIONS)],
        "weights_layout": "W[in, out] row-major (uz_nn: x @ W + b)",
        "block_transfer_target": 4,
        "payload_floats": int(sum(W.size + b.size for W, b in layers)),
    }
    (directory / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    written.append(directory / "manifest.json")
    return written


def read_csv(directory, sizes=(6, 64, 64, 1)) -> list[tuple[np.ndarray, np.ndarray]]:
    directory = Path(directory)
    layers = []
    for i, (n_in, n_out) in enumerate(zip(sizes[:-1], sizes[1:]), start=1):
        vals = {}
        for kind in ("weights", "bias"):
            text = (directory / f"layer{i}_{kind}.csv").read_text()
            vals[kind] = np.array([float(f.rstrip("fF")) for f in re.split(r"[,\s]+", text) if f], np.float32)
        layers.append((vals["weights"].reshape(n_in, n_out), vals["bias"].reshape(n_out)))
    return layers


def block_payload(agent_or_layers) -> bytes:
    values = np.concatenate([np.concatenate([W.reshape(-1), b.reshape(-1)]) for W, b in actor_layers(agent_or_layers)])
    values = values.astype("<f4")
    if not np.isfinite(values).all():
        raise ValueError("actor parameters must be finite")
    return values.tobytes()


def payload_to_layers(payload: bytes, sizes=(6, 64, 64, 1)) -> list[tuple[np.ndarray, np.ndarray]]:
    values = np.frombuffer(payload, "<f4")
    layers, pos = [], 0
    for n_in, n_out in zip(sizes[:-1], sizes[1:]):
        W = values[pos:pos + n_in * n_out].reshape(n_in, n_out)
        pos += n_in * n_out
        b = values[pos:pos + n_out]
        pos += n_out
        layers.append((W.copy(), b.copy()))
    if pos != values.size:
        raise ValueError(f"payload has {values.size} floats, expected {pos}")
    return layers


def uz_nn_forward(layers, obs) -> np.ndarray:
    """Reference of uz_nn_ff in float32: loops in the order of uz_matrix_multiply (C = A*B)."""
    x = np.asarray(obs, np.float32).reshape(1, -1)
    for (W, b), act in zip(layers, ACTIVATIONS):
        out = np.zeros((1, W.shape[1]), np.float32)
        for j in range(W.shape[1]):
            acc = np.float32(0.0)
            for i in range(W.shape[0]):
                acc = np.float32(acc + x[0, i] * W[i, j])
            out[0, j] = acc
        out = out + b
        x = np.maximum(out, 0.0) if act == "relu" else np.tanh(out)
    return x[0]


def export_all(agent, directory) -> dict:
    """CSV + manifest + ``actor_block.bin`` into ``directory``."""
    directory = Path(directory)
    files = write_csv(agent, directory)
    payload = block_payload(agent)
    (directory / "actor_block.bin").write_bytes(payload)
    return {"files": [str(p) for p in files] + [str(directory / "actor_block.bin")], "payload_bytes": len(payload)}
