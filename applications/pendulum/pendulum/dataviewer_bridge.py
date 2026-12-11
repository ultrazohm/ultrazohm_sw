"""Fake UltraZohm JavaScope device for the pendulum simulation (watch mode).

The simulator acts as the device side of the JavaScope wire protocol, so the real
``ultrazohm_dataviewer`` / ``ultrazohm_cli`` of this repository connects to it exactly as to
an UltraZohm:

* TCP ``11000``: device port. Device -> host frames ``<I status> + float32[(1 + C + 1) * S]``
  (slow data, C channels, slow-data ids; column-major), host -> device commands ``<If``.
* HTTP ``11001``: ``channel-mapping.json``, ``profile.json`` and ``dataviewer-workspace.zip``
  (a minimal fake ``ultrazohm_sw`` tree with a generated ``javascope.h`` for DataViewer's
  "Browse for ultrazohm_sw").

Geometry: the ``ultrazohm_cli`` on this branch requires exactly 20 channels
(``ultrazohm_cli/src/protocol.rs: CHANNELS``), so the simulator streams 20 channels with
15 samples per frame (1324 bytes). Signal names follow ``applications/pendulum/CONTRACT.md``
section 6 (``JSO_pd_*``) so recordings of simulation and bench line up.

Ported from zcllm_prototypes/mujoco_playground/src/motor_bench/dataviewer.py.
Networking never touches simulation state: commands and finished frames cross queues.
"""

from __future__ import annotations

import io
import json
import math
import queue
import select
import socket
import struct
import threading
import zipfile
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

import numpy as np

SAMPLES = 15
CHANNELS = 20
FRAME_BYTES = 4 + (CHANNELS + 2) * SAMPLES * 4  # 1324
COMMAND = struct.Struct("<If")
STATES = ("idle", "running", "control", "error")

COMMANDS: dict[str, int] = {"GUI_BTN_ZEROVALUE": 0, "Enable_System": 1, "Enable_Control": 2, "Stop": 3}
COMMANDS.update({f"Set_Send_Field_{i}": i + 3 for i in range(1, 21)})
COMMANDS.update({f"My_Button_{i}": i + 23 for i in range(1, 9)})
COMMANDS["Error_Reset"] = 32
SELECT_FIRST = 201

# Send fields (1-based) and buttons of the simulated device.
SEND_FIELDS = {
    1: "DDPG-Noise",  # exploration sigma in action units; < 0 restores the caller's noise
    2: "PD-Push",  # angular-velocity kick [rad/s] applied by My_Button_1
    3: "PD-Iq-Max",  # action scale [A]
}
BUTTON_PUSH = COMMANDS["My_Button_1"]
BUTTON_RESET = COMMANDS["My_Button_2"]
BUTTON_RANDOMIZE = COMMANDS["My_Button_3"]

# Fast signals (observable ids = list index). Names without the JSO_ prefix.
SIGNALS = [
    "ZEROVALUE",
    "time_s",
    "lifecheck",
    "pd_sample",
    "pd_episode",
    "pd_obs0",
    "pd_obs1",
    "pd_obs2",
    "pd_obs3",
    "pd_obs4",
    "pd_obs5",
    "pd_action",
    "pd_actor",
    "pd_noise",
    "pd_sigma",
    "pd_term",
    "pd_x",
    "pd_x_dot",
    "pd_theta",
    "pd_theta_dot",
    "pd_iq_ref",
    "pd_iq",
    "pd_force",
    "reward",
    "return",
    "last_return",
    "pd_upright",
]
INDEX = {name: i for i, name in enumerate(SIGNALS)}

INITIAL_CHANNELS = [
    "pd_x",
    "pd_theta",
    "pd_x_dot",
    "pd_theta_dot",
    "pd_action",
    "pd_actor",
    "pd_noise",
    "pd_iq_ref",
    "pd_iq",
    "reward",
    "return",
    "pd_sample",
    "pd_episode",
    "pd_term",
    "pd_sigma",
    "pd_force",
    "last_return",
    "pd_upright",
    "time_s",
    "lifecheck",
]

SLOW_SIGNALS = {"JSSD_ZEROVALUE": 0, "JSSD_FLOAT_time_s": 1, "JSSD_FLOAT_pd_episode": 2}


class Catalog:
    """Signal catalog, channel mapping, runtime profile and the fake workspace."""

    def __init__(self, sample_period_s: float = 0.01):
        self.dt = float(sample_period_s)
        self.names = list(SIGNALS)
        self.indices = dict(INDEX)
        initial = (INITIAL_CHANNELS + ["ZEROVALUE"] * CHANNELS)[:CHANNELS]
        self.mapping = dict(
            api_version=1,
            name="mujoco-pendulum-cart",
            repository=dict(name="mujoco-pendulum-cart", commit="pendulum26-simulator-v1"),
            channels=CHANNELS,
            samples_per_packet=SAMPLES,
            observables={f"JSO_{name}": i for i, name in enumerate(self.names)},
            slow_signals=dict(SLOW_SIGNALS),
            variables={label: COMMANDS[f"Set_Send_Field_{i}"] for i, label in SEND_FIELDS.items()},
            commands=COMMANDS,
            legacy_javascope_header=False,
            platform_state=dict(mask=0xC0000000, shift=30, values={str(i): s for i, s in enumerate(STATES)}),
        )
        self.profile = dict(
            schema_version=1,
            name="mujoco-pendulum-cart",
            sample_period_us=self.dt * 1e6,
            initial_channels={str(i): f"JSO_{name}" for i, name in enumerate(initial, 1)},
        )
        self.initial_selection = np.array([self.indices[n] for n in initial], dtype=int)

    def header(self) -> str:
        def enum(entries: dict[str, int], end: str) -> str:
            return "enum {\n" + "\n".join(f"{name}={value}," for name, value in entries.items()) + f"\n{end}\n}};\n"

        text = "// Generated pendulum simulator contract. Not firmware; do not flash.\n"
        text += enum(self.mapping["observables"], "JSO_ENDMARKER")
        text += enum(self.mapping["slow_signals"], "JSSD_ENDMARKER")
        text += enum(COMMANDS, "GUI_BTN_ENDMARKER")
        labels = [SEND_FIELDS.get(i, f"send_field_{i}") for i in range(1, 21)]
        text += "/* JavaScope display labels\nSND_FLD_ZEROVALUE=0,\n"
        text += "\n".join(f"{label}," for label in labels)
        text += "\nSND_FLD_ENDMARKER\n*/\n"
        return text

    def write(self, directory: Path) -> dict[str, bytes]:
        directory = Path(directory)
        directory.mkdir(parents=True, exist_ok=True)
        files = {"channel-mapping.json": self.mapping, "profile.json": self.profile}
        for name, value in files.items():
            (directory / name).write_text(json.dumps(value, indent=2) + "\n")
        workspace = directory / "dataviewer-workspace"
        include = workspace / "vitis/software/Baremetal/src/include"
        include.mkdir(parents=True, exist_ok=True)
        (include / "javascope.h").write_text(self.header())
        status = "#define JAVASCOPE_PLATFORM_STATE_MASK 0xC0000000\n"
        status += "".join(f"#define JAVASCOPE_PLATFORM_{s.upper()} 0x{i << 30:08X}\n" for i, s in enumerate(STATES))
        (include / "javascope_status.h").write_text(status)
        for name in ("shared/APU_RPU_shared.h", "FreeRTOS/main.h", "FreeRTOS/defines.h"):
            path = workspace / "vitis/software" / name
            path.parent.mkdir(parents=True, exist_ok=True)
            body = "// Generated pendulum simulator contract.\n"
            if name.endswith("defines.h"):
                body += f"#define JS_CHANNELS {CHANNELS}\n#define NETWORK_SEND_FIELD_SIZE {SAMPLES}\n"
            path.write_text(body)
        for folder in ("_user", "_user_standalone"):
            path = workspace / "artifacts" / folder
            path.mkdir(parents=True, exist_ok=True)
            (path / "settings.json").write_text(json.dumps(self.profile, indent=2) + "\n")
        (workspace / "README.txt").write_text(
            "MuJoCo pendulum-on-cart simulator workspace; not flashable firmware.\n"
            "In UZ DataViewer choose 'Browse for ultrazohm_sw' and select this folder,\n"
            "enter the simulator IP and device port (default 11000), then Connect.\n"
            "Stop removes the actor (iq = 0); Enable System + Enable Control re-enables it.\n"
            "Send fields: DDPG-Noise (sigma, <0 = training default), PD-Push (kick, rad/s), PD-Iq-Max (A).\n"
            "My_Button_1 = push the pendulum, My_Button_2 = new episode, My_Button_3 = new episode\n"
            "with randomised plant parameters. Units: x [m], theta [rad] (0 upright), iq [A], force [N].\n"
            f"Sample period {self.dt * 1e3:g} ms (one sample per 10 ms agent step).\n"
        )
        archive = io.BytesIO()
        with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED) as zipped:
            for path in sorted(workspace.rglob("*")):
                if path.is_file():
                    zipped.write(path, path.relative_to(directory))
        (directory / "dataviewer-workspace.zip").write_bytes(archive.getvalue())
        return {"/" + name: (directory / name).read_bytes() for name in (*files, "dataviewer-workspace.zip")}


class Protocol:
    """Device-side protocol state: channel selection, platform state, frame encoding."""

    def __init__(self, catalog: Catalog):
        self.catalog = catalog
        self.buffer = bytearray()
        self.selected = catalog.initial_selection.copy()
        self.state = 2  # the simulated actor runs until the DataViewer stops it
        self.led = False

    def commands(self, data: bytes):
        self.buffer.extend(data)
        while len(self.buffer) >= COMMAND.size:
            command, value = COMMAND.unpack(self.buffer[: COMMAND.size])
            del self.buffer[: COMMAND.size]
            if math.isfinite(value):
                yield command, value

    def apply(self, command: int, value: float) -> None:
        if SELECT_FIRST <= command < SELECT_FIRST + CHANNELS:
            if float(value).is_integer() and 0 <= value < len(self.catalog.names):
                self.selected[command - SELECT_FIRST] = int(value)
        elif command == 1 and self.state in (0, 3):
            self.state = 1
        elif command == 2 and self.state == 1:
            self.state = 2
        elif command == 3:
            self.state = 0

    def frame(self, values) -> bytes:
        values = np.asarray(values, dtype=np.float64)
        assert values.shape == (SAMPLES, len(self.catalog.names)), values.shape
        slow_ids = np.arange(SAMPLES) % 3
        slow = np.choose(slow_ids, [np.zeros(SAMPLES), values[:, INDEX["time_s"]], values[:, INDEX["pd_episode"]]])
        data = np.vstack([slow, values[:, self.selected].T, slow_ids]).astype("<f4")
        status = (self.state << 30) | 1 | (2 if self.state == 2 else 0)
        status |= (4 if self.state == 3 else 0) | (8 if self.led else 0)
        return struct.pack("<I", status) + data.tobytes()


def decode_frame(frame: bytes) -> tuple[int, np.ndarray, np.ndarray, np.ndarray]:
    """Host-side decode (tests): status, slow[S], channels[C, S], slow_ids[S]."""
    assert len(frame) == FRAME_BYTES, len(frame)
    status = struct.unpack_from("<I", frame)[0]
    data = np.frombuffer(frame, dtype="<f4", offset=4).reshape(CHANNELS + 2, SAMPLES)
    return status, data[0], data[1:-1], data[-1]


class DeviceServer:
    """One device client, bounded queues, separate TCP and metadata threads."""

    def __init__(self, catalog: Catalog, directory, host="0.0.0.0", port=11000, config_port=11001):
        resources = catalog.write(directory)
        self.catalog = catalog
        self.commands: queue.Queue = queue.Queue(256)
        self.frames: queue.Queue = queue.Queue(64)
        self.lock = threading.Lock()
        self.generation = 0
        self.connected = False
        self.stop_event = threading.Event()
        self.reset = threading.Event()
        self.error: BaseException | None = None
        self.listener = socket.socket()
        self.listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        try:
            self.listener.bind((host, port))
            self.listener.listen(2)
            self.listener.setblocking(False)
            self.port = self.listener.getsockname()[1]

            class Handler(BaseHTTPRequestHandler):
                def do_GET(self):  # noqa: N802
                    path = self.path.split("?", 1)[0]
                    body = resources.get(path)
                    if path == "/":
                        body = (
                            "<h1>MuJoCo pendulum - UZ DataViewer</h1>"
                            "<p>Download and extract the workspace. In DataViewer select it "
                            "with Browse for ultrazohm_sw, then connect to this machine "
                            f"on device port {self.server.device_port}.</p>"
                            '<p><a href="/dataviewer-workspace.zip">Download workspace</a></p>'
                            '<a href="/channel-mapping.json">Channel mapping</a> | '
                            '<a href="/profile.json">Profile</a>'
                        ).encode()
                    if body is None:
                        self.send_error(404)
                        return
                    self.send_response(200)
                    kind = (
                        "application/zip"
                        if path.endswith(".zip")
                        else "text/html; charset=utf-8"
                        if path == "/"
                        else "application/json"
                    )
                    self.send_header("Content-Type", kind)
                    self.send_header("Content-Length", str(len(body)))
                    self.end_headers()
                    self.wfile.write(body)

                def log_message(self, *_):
                    pass

            self.http = ThreadingHTTPServer((host, config_port), Handler)
            self.http.device_port = self.port  # type: ignore[attr-defined]
        except BaseException:
            self.listener.close()
            raise
        self.config_port = self.http.server_port
        self.thread = threading.Thread(target=self._run, name="uz-device", daemon=True)
        self.http_thread = threading.Thread(target=self.http.serve_forever, name="uz-catalog", daemon=True)
        self.thread.start()
        self.http_thread.start()

    def connection(self) -> tuple[int, bool]:
        with self.lock:
            return self.generation, self.connected

    def disconnect(self) -> None:
        with self.lock:
            self.generation += 1
            self.connected = False
            self.reset.set()

    def publish(self, generation: int, frame: bytes) -> None:
        if self.connection() != (generation, True):
            return
        try:
            self.frames.put((generation, frame), timeout=0.1)
        except queue.Full:
            print("UZ client too slow: disconnecting; reconnect for a new acquisition.", flush=True)
            self.disconnect()

    def _run(self) -> None:
        client = None
        pending = b""
        parser = Protocol(self.catalog)
        epoch = 0
        try:
            while not self.stop_event.is_set():
                if self.reset.is_set():
                    if client:
                        client.close()
                    client, pending = None, b""
                    self.reset.clear()
                if not pending:
                    try:
                        generation, frame = self.frames.get_nowait()
                        if client and generation == epoch:
                            pending = frame
                    except queue.Empty:
                        pass
                readable, writable, _ = select.select(
                    [self.listener] + ([client] if client else []),
                    [client] if client and pending else [],
                    [],
                    0.002,
                )
                if self.listener in readable:
                    new, _ = self.listener.accept()
                    if client:
                        client.close()
                    client, pending = new, b""
                    client.setblocking(False)
                    client.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                    parser.buffer.clear()
                    with self.lock:
                        self.generation += 1
                        epoch = self.generation
                        self.connected = True
                    continue
                try:
                    if client and client in readable:
                        data = client.recv(4096)
                        if not data:
                            raise ConnectionError("closed")
                        for command, value in parser.commands(data):
                            if command not in (0, 65535):
                                self.commands.put_nowait((epoch, command, value))
                    if client and client in writable:
                        try:
                            sent = client.send(pending)
                            pending = pending[sent:]
                        except BlockingIOError:
                            pass
                except (OSError, queue.Full):
                    self.disconnect()
        except Exception as exc:  # noqa: BLE001
            self.error = exc
            self.disconnect()
        finally:
            if client:
                client.close()
            self.listener.close()

    def close(self) -> None:
        self.stop_event.set()
        self.thread.join(timeout=2)
        self.http.shutdown()
        self.http.server_close()
        self.http_thread.join(timeout=2)


class DataViewerBridge:
    """Simulation-thread side: drains commands, assembles frames from per-step rows."""

    def __init__(self, server: DeviceServer):
        self.server = server
        self.catalog = server.catalog
        self.protocol = Protocol(self.catalog)
        self.generation = -1
        self.pending: list[np.ndarray] = []

    @property
    def status(self) -> str:
        connected = self.server.connection()[1]
        return f"UZ DataViewer: {'connected' if connected else 'waiting on :' + str(self.server.port)} | {STATES[self.protocol.state]}"

    @property
    def enabled(self) -> bool:
        return self.protocol.state == 2

    def poll(self) -> list[tuple[int, float]]:
        """Apply protocol commands; return (command, value) pairs for the simulation."""
        if self.server.error is not None:
            raise RuntimeError("UltraZohm device server failed") from self.server.error
        generation, connected = self.server.connection()
        if generation != self.generation:
            self.generation = generation
            self.protocol.selected[:] = self.catalog.initial_selection
            self.pending.clear()
        out = []
        while True:
            try:
                epoch, command, value = self.server.commands.get_nowait()
            except queue.Empty:
                break
            if epoch != generation or not connected:
                continue
            self.protocol.apply(command, value)
            out.append((command, value))
        return out

    def sample(self, values: np.ndarray) -> None:
        if self.server.connection() != (self.generation, True):
            self.pending.clear()
            return
        self.pending.append(np.asarray(values, dtype=np.float64))
        if len(self.pending) == SAMPLES:
            self.server.publish(self.generation, self.protocol.frame(self.pending))
            self.pending.clear()
