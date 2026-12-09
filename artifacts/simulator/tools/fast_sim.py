"""Host trainer against libsim.so in one process, without the CLI service and without real time.

The firmware actor, sequencer and upload run exactly as in sim_server.py, but the simulated time
only advances when the trainer waits, sleeps or reads. A 10 s episode takes well under a second,
so a training run is limited by the host updates. libsim.so has one global state: one run per
process.

Usage: python fast_sim.py [trainer options]      (the options of train_pt1_live.py)
       e.g. python fast_sim.py --plant real --mode sweep --passes 1 --warmup-episodes 0 \
                --speed-schedule=0,0,100 --output /tmp/run
Environment: FAST_SIM_DIAG=1 adds actor and critic diagnostics to diagnostics.jsonl.
"""
import contextlib
import ctypes
import json
import os
import pathlib
import re
import sys
import time as real_time
from types import SimpleNamespace

import numpy as np
import polars as pl

TOOLS = pathlib.Path(__file__).resolve().parent
ROOT = TOOLS.parents[2]
sys.path.insert(0, str(ROOT / "applications/pt1"))

CHANNELS = 40
SELECT_FIRST_ID = 201
RATE = 10_000
KEEP_ROWS = 1_500_000  # more than two episodes of the length of the melody
RECORDING = {"number": 1, "handle": "fast_sim"}


def enum_names(header, name):
    """Identifiers of a C enum in order (value = index)."""
    body = re.search(rf"enum\s+{name}\s*\{{(.*?)\}}", header, re.DOTALL).group(1)
    body = re.sub(r"//[^\n]*|/\*.*?\*/", "", body, flags=re.DOTALL)
    return [field.split("=")[0].strip() for field in body.split(",") if field.strip()]


def labels(header, first, last):
    """Display labels between two markers of the commented GUI section."""
    body = re.search(rf"{first}=0,(.*?){last}", header, re.DOTALL).group(1)
    return [field.strip() for field in body.split(",") if field.strip()]


class FastSim:
    """The part of ultrazohm_cli.Client that the trainer uses, on libsim.so."""

    def __init__(self):
        header = (ROOT / "vitis/software/Baremetal/src/include/javascope.h").read_text()
        commands = enum_names(header, "gui_button_mapping")
        self.command = {name: index for index, name in enumerate(commands)}
        self.observable = {name: index for index, name
                           in enumerate(enum_names(header, "JS_OberservableData"))}
        fields = labels(header, "SND_FLD_ZEROVALUE", "SND_FLD_ENDMARKER")
        self.variable = {label: self.command[f"Set_Send_Field_{slot}"]
                         for slot, label in enumerate(fields, 1)}
        self.lib = ctypes.CDLL(str(TOOLS / "libsim.so"))
        self.lib.sim_packet.restype = ctypes.c_uint32
        self.lib.sim_packet.argtypes = [
            ctypes.POINTER(ctypes.c_float), ctypes.c_int, ctypes.POINTER(ctypes.c_uint32),
            ctypes.POINTER(ctypes.c_float), ctypes.c_int, ctypes.POINTER(ctypes.c_int)]
        self.lib.sim_init()
        self.names = [None] * CHANNELS
        self.queue = []
        # Rows [first, count) are kept in buffer[:count - first]; the oldest go when it is full.
        self.buffer = np.zeros((2 * KEEP_ROWS, CHANNELS), dtype=np.float32)
        self.first = 0
        self.count = 0
        self.status_word = 1
        self.before_advance = None  # hook(sim, samples) for experiments

    # -- simulation
    def advance(self, samples):
        samples = int(max(samples, len(self.queue)))
        if samples <= 0:
            return
        if self.before_advance is not None:
            self.before_advance(self, samples)
            samples = int(max(samples, len(self.queue)))
        used = self.count - self.first
        if used + samples > len(self.buffer):
            keep = min(used, KEEP_ROWS)
            self.buffer[:keep] = self.buffer[used - keep:used]
            self.first = self.count - keep
            used = keep
        data = self.buffer[used:used + samples]
        count = len(self.queue)
        ids = (ctypes.c_uint32 * max(count, 1))(*[command for command, _ in self.queue])
        values = (ctypes.c_float * max(count, 1))(*[value for _, value in self.queue])
        consumed = ctypes.c_int(0)
        self.status_word = self.lib.sim_packet(
            data.ctypes.data_as(ctypes.POINTER(ctypes.c_float)), samples, ids, values, count,
            ctypes.byref(consumed))
        assert consumed.value == count
        self.queue.clear()
        self.count += samples

    def send(self, command, value=0.0):
        self.queue.append((int(command), float(value)))
        self.advance(2)

    def rows(self, start, stop, channels=None):
        if start < self.first:
            raise RuntimeError("rows are no longer kept")
        block = self.buffer[start - self.first:stop - self.first]
        names = [name for name in self.names if name is not None] if channels is None else channels
        return pl.DataFrame({name: block[:, self.names.index(name)].copy() for name in names})

    # -- client API
    def status(self):
        buttons = [bool(self.status_word & (1 << 4)), bool(self.status_word & (1 << 5))] + [False] * 6
        return {"state": {"connected": True, "user_buttons": buttons},
                "logging": {"fast": {"phase": "recording", "handle": RECORDING["handle"]}}}

    def stop(self):
        self.send(self.command["Stop"])

    def enable_system(self):
        self.send(self.command["Enable_System"])

    def enable_control(self):
        self.send(self.command["Enable_Control"])

    def button(self, number):
        self.send(self.command[f"My_Button_{number}"])

    def set_variable(self, name, value):
        self.send(self.variable[name], value)

    def set_observable(self, name, slot):
        self.names[slot - 1] = name
        self.send(SELECT_FIRST_ID + slot - 1, self.observable[name])

    def data_info(self, recording=None):
        self.advance(20)
        return {"start": self.first, "stop": self.count}

    def tail(self, n, recording=None, channels=None):
        self.advance(20)
        return self.rows(max(self.first, self.count - n), self.count, channels)

    def read_range(self, start, stop, recording=None):
        return self.rows(start, stop)


class SimClock:
    """Stands in for the time module: the simulation is the clock."""

    def __init__(self, sim):
        self.sim = sim

    def monotonic(self):
        return self.sim.count / RATE

    def perf_counter(self):
        return real_time.perf_counter()

    def sleep(self, seconds):
        self.sim.advance(round(seconds * RATE))


def diagnostics(trainer):
    """Actor and critic numbers after every training call, for the trip analysis."""
    import torch

    learn = trainer.learn
    path = trainer.args.output / "diagnostics.jsonl"
    zero = torch.zeros(1, 9)

    def wrapped(episodes, **options):
        losses = learn(episodes, **options)
        actor, critic = trainer.learner.actor, trainer.learner.critic
        with torch.no_grad():
            offset = actor(zero)[0]
            size = min(len(trainer.replay), 20000)
            index = np.random.default_rng(0).integers(0, len(trainer.replay), size=size)
            obs = torch.from_numpy(trainer.replay.obs[index])
            data_action = torch.from_numpy(trainer.replay.action[index])
            policy_action = actor(obs)
            q_data = critic(torch.cat((obs, data_action), 1))
            q_policy = critic(torch.cat((obs, policy_action), 1))
            q_zero = critic(torch.cat((obs, torch.zeros_like(data_action)), 1))
        entry = {
            "episode_samples": int(sum(e.obs.shape[0] for e in episodes)),
            "tripped": bool(episodes[-1].tripped),
            "transitions": len(trainer.replay),
            "actor_at_zero": [float(x) for x in offset],
            "policy_action_abs_mean": float(policy_action.abs().mean()),
            "policy_action_abs_p99": float(policy_action.abs().quantile(0.99)),
            "data_action_abs_mean": float(data_action.abs().mean()),
            "data_action_abs_p99": float(data_action.abs().quantile(0.99)),
            "q_data_mean": float(q_data.mean()), "q_policy_mean": float(q_policy.mean()),
            "q_zero_mean": float(q_zero.mean()),
            "obs_abs_p99": [float(x) for x in obs.abs().quantile(0.99, dim=0)],
        }
        with path.open("a", encoding="utf-8") as log:
            log.write(json.dumps(entry) + "\n")
        return losses

    trainer.learn = wrapped


def run(argv, setup=None):
    """Train as train_pt1_live.py does; setup(sim, modules) may install experiment hooks."""
    import pmsm_bench
    import train_pt1_live
    import update_parameters_prototype

    args = train_pt1_live.parse_args([*argv, "--no-viewer", "--exit-after-training"])
    args.output.mkdir(parents=True, exist_ok=False)
    (args.output / "settings.json").write_text(json.dumps(vars(args), default=str, indent=2))
    sim = FastSim()
    clock = SimClock(sim)
    pmsm_bench.time = clock
    update_parameters_prototype.time = clock

    @contextlib.contextmanager
    def recording(_uz, _output):
        yield RECORDING

    train_pt1_live.continuous_recording = recording
    import block_transfer

    class SimBlockTransfer:
        """block_transfer.BlockTransfer on the simulator: the shim plays the A53."""

        def __init__(self, *_args, **_kwargs):
            sim.lib.sim_block_transfer.restype = ctypes.c_uint32
            sim.lib.sim_block_transfer.argtypes = [ctypes.c_uint32, ctypes.c_char_p, ctypes.c_uint32,
                                                   ctypes.c_uint32]

        def send(self, target, payload, timeout=None):
            import zlib

            payload = bytes(payload)
            status = sim.lib.sim_block_transfer(target, payload, len(payload), zlib.crc32(payload))
            if status != 0:
                raise block_transfer.BlockTransferError(
                    f"Block for target {target} not taken: "
                    f"{block_transfer.STATUS.get(status, status)}", status)
            return 0.0

        def close(self):
            pass

    block_transfer.BlockTransfer = SimBlockTransfer
    if os.environ.get("FAST_SIM_DIAG"):
        init = pmsm_bench.Trainer.__init__

        def with_diagnostics(self, *a, **k):
            init(self, *a, **k)
            diagnostics(self)

        pmsm_bench.Trainer.__init__ = with_diagnostics
    if setup is not None:
        setup(sim, SimpleNamespace(pmsm_bench=pmsm_bench, args=args))
    started = real_time.perf_counter()
    pmsm_bench.run_pmsm_training(args, sim)
    print(f"fast_sim: {sim.count / RATE:.0f} s of plant time in "
          f"{real_time.perf_counter() - started:.0f} s", flush=True)


if __name__ == "__main__":
    run(sys.argv[1:])
