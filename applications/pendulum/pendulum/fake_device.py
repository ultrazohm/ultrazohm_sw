"""Real-time fake UltraZohm: the pendulum firmware emulation behind the real wire protocols.

``FakeDevice`` runs ``fake_uz.FakeUZ`` (firmware of CONTRACT.md sections 4-7 on the MuJoCo
plant, ISR-rate physics, the firmware's catch controller and RESET/SETTLE sequencer) paced to
wall-clock time, and serves it the way the board does, so the *real* host stack connects to it
unchanged ("fake real" bench):

* JavaScope device port (TCP, default 11000): 40 channels x 15 samples per frame at 10 kHz,
  commands ``<If`` (enable/stop, send fields, buttons, channel selection 201..). IDs come from
  the channel mapping of this checkout (``ultrazohm_cli.configuration.channel_mapping``), i.e.
  exactly what ``ultrazohm_cli`` / the DataViewer use for the real firmware.
* Block transfer port (TCP, default 11002; the board uses 1001): ``applications/pt1/block_transfer.py``
  protocol (magic, target, length, CRC-32 -> payload -> magic, status). Targets 4 (actor) and 16 (song).
* Optional MuJoCo Studio in the browser (default port 8080) showing the emulated bench.

    python -m applications.pendulum.pendulum.fake_device       # then e.g.
    python applications/pendulum/train_uz.py scratch --device 127.0.0.1:11000 --block-port 11002
    # or simply: train_uz.py scratch --fake-live [--viewer]   (starts this as a subprocess)

Pacing: one agent step (100 ISR rows) per 10 ms of wall-clock time (``speed`` scales it). Rows
are never dropped (the ISR counter stays gapless); if the host lags, the frames queue up as in
the firmware's JavaScope queue, and a client that falls more than ``MAX_QUEUE_S`` behind is
disconnected.
"""

import argparse
import contextlib
import json
import math
import queue
import select
import signal
import socket
import struct
import sys
import threading
import time
import zlib
from collections import deque
from dataclasses import dataclass
from pathlib import Path

import numpy as np

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parents[3]))

from applications.pendulum.pendulum import fake_uz  # noqa: E402
from applications.pendulum.pendulum import live_viewer  # noqa: E402
from applications.pendulum.pendulum import params as params_module  # noqa: E402
from applications.pendulum.pendulum import plant as plant_module  # noqa: E402
from applications.pendulum.pendulum import uz_bench as ub  # noqa: E402

ROOT = Path(__file__).resolve().parents[3]
COMMAND = struct.Struct("<If")
BLOCK_MAGIC = 0x54425A55
BLOCK_HEADER = struct.Struct("<IIII")
BLOCK_STATUS = {"ok": 0, "header": 1, "target": 2, "length": 3, "busy": 4, "crc": 5, "refused": 6}
MAX_BLOCK_BYTES = 0x02000000
MAX_QUEUE_S = 30.0
MAX_DEBT_S = 0.25
STATES = (ub.PLATFORM_IDLE, ub.PLATFORM_RUNNING, ub.PLATFORM_CONTROL, ub.PLATFORM_ERROR)


def load_mapping(repo=ROOT, path=None):
    """Channel mapping of the firmware in ``repo`` (the same one ultrazohm_cli derives)."""
    if path is not None:
        return json.loads(Path(path).read_text())
    from ultrazohm_cli.configuration import channel_mapping

    mapping = channel_mapping(repo)
    return json.loads(mapping) if isinstance(mapping, str) else dict(mapping)


class Wire:
    """Command decoding and frame encoding for one channel mapping."""

    def __init__(self, mapping):
        self.channels = int(mapping["channels"])
        self.samples = int(mapping["samples_per_packet"])
        self.frame_bytes = 4 + (self.channels + 2) * self.samples * 4
        commands = mapping["commands"]
        self.enable_system = commands["Enable_System"]
        self.enable_control = commands["Enable_Control"]
        self.stop = commands["Stop"]
        self.select_first = int(mapping.get("javascope", {}).get("select_channel_first_id", 201) or 201)
        labels = {command_id: label for label, command_id in mapping["variables"].items()}
        self.fields = {}  # command id -> contract send-field label (unnamed fields are ignored)
        self.buttons = {}  # command id -> button number
        for name, command_id in commands.items():
            if name.startswith("Set_Send_Field_"):
                label = labels.get(command_id)
                if label is not None and label in fake_uz.DEFAULT_FIELDS:
                    self.fields[command_id] = label
            elif name.startswith("My_Button_"):
                self.buttons[command_id] = int(name.rsplit("_", 1)[1])
        # observable id -> column of FakeUZ rows (40 contract channels) or a derived signal
        self.observables = dict(mapping["observables"])
        self.n_observables = max(self.observables.values()) + 1
        self.slow_count = max(mapping["slow_signals"].values()) + 1
        self.slow_ids = mapping["slow_signals"]
        mask = int(mapping.get("platform_state", {}).get("mask", 0xC0000000))
        self.state_shift = int(mapping.get("platform_state", {}).get("shift", 30))
        self.state_mask = mask
        self.selected = np.zeros(self.channels, dtype=np.int64)  # all channels on ZEROVALUE

    def decode(self, buffer):
        """Yield (command, value) from a bytearray; consumed bytes are removed."""
        while len(buffer) >= COMMAND.size:
            command, value = COMMAND.unpack(bytes(buffer[:COMMAND.size]))
            del buffer[:COMMAND.size]
            if command in (0, 65535) or not math.isfinite(value):
                continue
            yield command, value

    def select(self, command, value):
        """Channel selection command; True if it was one."""
        if self.select_first <= command < self.select_first + self.channels:
            if float(value).is_integer() and 0 <= value < self.n_observables:
                self.selected[command - self.select_first] = int(value)
            return True
        return False

    def all_observables(self, rows):
        """(n, n_observables) values of every observable for FakeUZ rows (n, 40)."""
        n = rows.shape[0]
        values = np.zeros((n, self.n_observables), np.float32)
        for name, index in self.observables.items():
            column = fake_uz.COL.get(name)
            if column is not None:
                values[:, index] = rows[:, column]
        isr = rows[:, fake_uz.COL[ub.ISR]]
        for name, value in (("JSO_lifecheck", np.mod(isr, 1000)), ("JSO_ISR_Period_us", 100.0),
                            ("JSO_ISR_ExecTime_us", 20.0)):
            if name in self.observables:
                values[:, self.observables[name]] = value
        return values

    def frame(self, values, status, slow_start, time_s):
        """One frame from (samples, n_observables) values."""
        slow_ids = (slow_start + np.arange(self.samples)) % self.slow_count
        slow = np.zeros(self.samples, np.float32)
        for name, value in (("JSSD_FLOAT_SecondsSinceSystemStart", time_s), ("JSSD_FLOAT_ISR_Period_us", 100.0),
                            ("JSSD_FLOAT_ISR_ExecTime_us", 20.0), ("JSSD_FLOAT_Milliseconds", (time_s * 1e3) % 1000.0)):
            index = self.slow_ids.get(name)
            if index is not None:
                slow[slow_ids == index] = value
        data = np.vstack([slow, values[:, self.selected].T, slow_ids]).astype("<f4")
        return struct.pack("<I", status) + data.tobytes()

    def status(self, platform):
        code = STATES.index(platform) if platform in STATES else 0
        status = (code << self.state_shift) & self.state_mask
        status |= 1  # ready
        if platform == ub.PLATFORM_CONTROL:
            status |= 2
        if platform == ub.PLATFORM_ERROR:
            status |= 4
        return status


@dataclass
class BlockRequest:
    target: int
    payload: bytes
    done: threading.Event
    status: int = 0


class FakeDevice:
    """Real-time FakeUZ behind the JavaScope and block-transfer TCP protocols (see module doc)."""

    def __init__(self, P=None, *, mapping=None, host="127.0.0.1", port=11000, block_port=11002,
                 http_port=8080, plant_params=None, seed=0, speed=1.0, log=print):
        self.P = P or params_module.load()
        self.log = log
        self.wire = Wire(mapping or load_mapping())
        self.fake = fake_uz.FakeUZ(self.P, plant_params=plant_params, seed=seed, fast_reset=False,
                                   isr_physics=True, firmware_catch=True)
        self.fake.start_logging()
        self.speed = float(speed)
        self.commands: queue.Queue = queue.Queue(4096)
        self.blocks: queue.Queue = queue.Queue(8)
        self.stop_event = threading.Event()
        self.error: BaseException | None = None
        self.lock = threading.Lock()
        self.client_generation = 0
        self.connected = False
        self.frames: deque = deque()
        self.max_frames = int(MAX_QUEUE_S * 10_000 / self.wire.samples)
        self.rows = np.zeros((0, len(fake_uz.NAMES)), np.float32)
        self.slow_position = 0
        self.sim_time = 0.0
        self.realtime = 0.0
        self.history: deque = deque(maxlen=1500)
        self.viewer = None
        self.listener = self._listen(host, port)
        self.block_listener = self._listen(host, block_port)
        self.port = self.listener.getsockname()[1]
        self.block_port = self.block_listener.getsockname()[1]
        self.http_port = http_port
        if http_port is not None:
            self._launch_viewer(http_port)
        self.threads = [threading.Thread(target=self._sim, name="fake-uz-sim", daemon=True),
                        threading.Thread(target=self._device, name="fake-uz-javascope", daemon=True),
                        threading.Thread(target=self._block_server, name="fake-uz-block", daemon=True)]
        for thread in self.threads:
            thread.start()

    @staticmethod
    def _listen(host, port):
        listener = socket.socket()
        listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        try:
            listener.bind((host, port))
            listener.listen(2)
        except BaseException:
            listener.close()
            raise
        listener.settimeout(0.1)
        return listener

    # ---- simulation ------------------------------------------------------------------------

    def _apply(self, command, value):
        fake, wire = self.fake, self.wire
        if wire.select(command, value):
            return
        if command == wire.stop:
            fake.stop()
            while fake.operator_log:
                self.log(fake.operator_log.pop(0))
        elif command == wire.enable_system:
            fake.enable_system()
        elif command == wire.enable_control:
            fake.enable_control()
        elif command in wire.fields:
            fake.set_variable(wire.fields[command], value)
        elif command in wire.buttons:
            fake.button(wire.buttons[command])

    def _serve_blocks(self):
        while True:
            try:
                request = self.blocks.get_nowait()
            except queue.Empty:
                return
            targets = (int(self.P["block_transfer"]["actor_target"]), int(self.P["block_transfer"]["song_target"]))
            if request.target not in targets:
                request.status = BLOCK_STATUS["target"]
            elif self.fake.seq == ub.SEQ_RUN or self.fake.nn_upload["active"]:
                request.status = BLOCK_STATUS["busy"]
            else:
                try:
                    self.fake.receive_block(request.target, request.payload)
                    request.status = BLOCK_STATUS["ok"]
                except (ValueError, RuntimeError):
                    request.status = BLOCK_STATUS["length"]
            request.done.set()

    def step(self):
        """One agent period: commands, blocks, 100 ISRs; returns the new rows."""
        while True:
            try:
                generation, command, value = self.commands.get_nowait()
            except queue.Empty:
                break
            if generation == self.client_generation:
                self._apply(command, value)
        self._serve_blocks()
        self.fake.agent_step()
        while self.fake.operator_log:
            self.log(self.fake.operator_log.pop(0))
        rows = np.concatenate(self.fake.chunks) if len(self.fake.chunks) > 1 else self.fake.chunks[0]
        self.fake.chunks.clear()
        self.fake.total = 0
        self.sim_time += rows.shape[0] / 10_000.0
        return rows

    def _publish_rows(self, rows):
        self.rows = np.concatenate([self.rows, rows]) if self.rows.size else rows
        samples = self.wire.samples
        n_frames = self.rows.shape[0] // samples
        if not n_frames:
            return
        take, self.rows = self.rows[:n_frames * samples], self.rows[n_frames * samples:]
        values = self.wire.all_observables(take)
        status = self.wire.status(self.fake.platform)
        frames = []
        for index in range(n_frames):
            frames.append(self.wire.frame(values[index * samples:(index + 1) * samples], status,
                                          self.slow_position, self.sim_time))
            self.slow_position = (self.slow_position + samples) % self.wire.slow_count
        with self.lock:
            if self.connected:
                self.frames.extend(frames)

    def _sim(self):
        dt = 1.0 / float(self.P["timing"]["agent_hz"])
        wall = time.monotonic()
        debt = 0.0
        report_wall, report_sim = wall, 0.0
        last_view = 0.0
        try:
            while not self.stop_event.is_set():
                now = time.monotonic()
                debt = min(MAX_DEBT_S, debt + (now - wall) * self.speed)
                wall = now
                while debt >= dt and not self.stop_event.is_set():
                    rows = self.step()
                    debt -= dt
                    if self.viewer is not None:
                        self.view.stepped(self.fake.plant.data)
                    self._publish_rows(rows)
                    r = rows[0]
                    self.history.append((self.sim_time, r[fake_uz.COL[ub.X]], r[fake_uz.COL[ub.THETA]],
                                         r[fake_uz.COL["JSO_pd_iq_ref"]], r[fake_uz.COL[ub.ACTION]]))
                if self.viewer is not None and now - last_view >= live_viewer.VIEW_SYNC_S:
                    self._sync_viewer(now, debt / dt)
                    last_view = now
                if now - report_wall >= 1.0:
                    self.realtime = 100.0 * (self.sim_time - report_sim) / (now - report_wall)
                    report_wall, report_sim = now, self.sim_time
                time.sleep(0.001)
        except BaseException as exc:  # noqa: BLE001 - surfaced by check()
            self.error = exc
            self.stop_event.set()

    # ---- JavaScope TCP ---------------------------------------------------------------------

    def _device(self):
        client, pending, buffer = None, b"", bytearray()
        try:
            while not self.stop_event.is_set():
                sockets = [self.listener] + ([client] if client else [])
                with self.lock:
                    has_frames = bool(self.frames)
                readable, writable, _ = select.select(sockets, [client] if client and (pending or has_frames) else [],
                                                      [], 0.002)
                if self.listener in readable:
                    new, address = self.listener.accept()
                    if client:
                        client.close()
                    client, pending, buffer = new, b"", bytearray()
                    client.setblocking(False)
                    client.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                    with self.lock:
                        self.frames.clear()  # a new connection purges the queued samples
                        self.client_generation += 1
                        self.connected = True
                    self.log(f"JavaScope client connected from {address[0]}:{address[1]}")
                    continue
                if client is None:
                    continue
                try:
                    if client in readable:
                        data = client.recv(65536)
                        if not data:
                            raise ConnectionError("client closed the connection")
                        buffer.extend(data)
                        generation = self.client_generation
                        for command, value in self.wire.decode(buffer):
                            self.commands.put((generation, command, value), timeout=1.0)
                    if client in writable:
                        if not pending:
                            with self.lock:
                                if len(self.frames) > self.max_frames:
                                    raise ConnectionError(f"client more than {MAX_QUEUE_S:.0f} s behind")
                                batch = [self.frames.popleft() for _ in range(min(len(self.frames), 64))]
                            pending = b"".join(batch)
                        if pending:
                            try:
                                sent = client.send(pending)
                                pending = pending[sent:]
                            except BlockingIOError:
                                pass
                except (OSError, ConnectionError, queue.Full) as error:
                    self.log(f"JavaScope client disconnected ({error})")
                    client.close()
                    client, pending = None, b""
                    with self.lock:
                        self.frames.clear()
                        self.client_generation += 1
                        self.connected = False
        except BaseException as exc:  # noqa: BLE001
            self.error = exc
            self.stop_event.set()
        finally:
            if client:
                client.close()

    # ---- block transfer TCP ----------------------------------------------------------------

    @staticmethod
    def _recv_exact(connection, n):
        data = bytearray()
        while len(data) < n:
            part = connection.recv(min(n - len(data), 1 << 20))
            if not part:
                raise ConnectionError("closed")
            data.extend(part)
        return bytes(data)

    def _block_server(self):
        while not self.stop_event.is_set():
            try:
                connection, _ = self.block_listener.accept()
            except (TimeoutError, socket.timeout):
                continue
            except OSError:
                return
            threading.Thread(target=self._block_client, args=(connection,), daemon=True).start()

    def _block_client(self, connection):
        with connection:
            connection.settimeout(30.0)
            while not self.stop_event.is_set():
                try:
                    header = self._recv_exact(connection, BLOCK_HEADER.size)
                except (ConnectionError, OSError):
                    return
                magic, target, length, crc = BLOCK_HEADER.unpack(header)
                if magic != BLOCK_MAGIC or not 0 < length <= MAX_BLOCK_BYTES:
                    connection.sendall(struct.pack("<II", BLOCK_MAGIC, BLOCK_STATUS["header"]))
                    return
                try:
                    payload = self._recv_exact(connection, length)
                except (ConnectionError, OSError):
                    return
                if zlib.crc32(payload) != crc:
                    status = BLOCK_STATUS["crc"]
                else:
                    request = BlockRequest(target, payload, threading.Event())
                    self.blocks.put(request)
                    status = request.status if request.done.wait(10.0) else 7
                connection.sendall(struct.pack("<II", BLOCK_MAGIC, status))
                if status:
                    return

    # ---- viewer ----------------------------------------------------------------------------

    def _launch_viewer(self, port):
        from mujoco.studio import app as studio_app
        from mujoco.studio import launch_web, messages, plugin, viewer_protocol
        from mujoco.studio.dear_imgui import dear_imgui as imgui
        from mujoco.studio.implot import implot

        @dataclass(frozen=True)
        class BenchSnapshot(messages.Snapshot):
            rows: np.ndarray
            text: str

        class BenchPanel(plugin.ViewerPlugin):
            def __init__(self):
                self.rows = np.zeros((0, 5))
                self.text = "Waiting for the fake UltraZohm ..."
                self.window = 10.0

            @messages.handler
            def telemetry(self, event: BenchSnapshot):
                self.rows, self.text = event.rows, event.text

            def plot(self, title, unit, series):
                rows = self.rows
                if not len(rows):
                    return
                end = rows[-1, 0]
                start = max(0.0, end - self.window)
                rows = live_viewer.thin(rows[rows[:, 0] >= start])
                if implot.BeginPlot(title, imgui.Vec2(-1, 150)):
                    implot.SetupAxes("time [s]", unit, 0, implot.AxisFlags.AutoFit)
                    implot.SetupAxisLimits(implot.Axis.X1, start, max(end, start + 0.01), imgui.Cond.Always)
                    for label, column in series:
                        implot.PlotLine(label, rows[:, 0].tolist(), rows[:, column].tolist())
                    implot.EndPlot()

            @messages.handler
            def build_gui(self, _: messages.BuildGuiEvent):
                imgui.SetNextWindowSize(imgui.Vec2(480, 700), imgui.Cond.FirstUseEver)
                if imgui.Begin("Fake UltraZohm - pendulum bench"):
                    for line in self.text.split("\n"):
                        imgui.TextUnformatted(line)
                    _, self.window = imgui.SliderFloat("history [s]", self.window, 2.0, 15.0, "%.0f")
                    self.plot("Cart position", "m", [("x", 1)])
                    self.plot("Pendulum angle", "rad", [("theta (0 = up)", 2)])
                    self.plot("Current reference", "A", [("iq_ref", 3)])
                    self.plot("Action", "-", [("action", 4)])
                imgui.End()

        self._snapshot = BenchSnapshot
        config = viewer_protocol.ViewerConfig(title="Fake UltraZohm - pendulum bench", gfx="web",
                                              http_port=port, open_browser=False)
        self.viewer = launch_web.launch(config, plugins=[studio_app.App(), BenchPanel()])
        self.view = live_viewer.SmoothView(self.fake.plant.model, self.fake.plant.data)
        self.viewer.set_model(self.fake.plant.model, data=self.view.data)
        self._last_publish = 0.0

    def status_text(self):
        f = self.fake
        x, _, theta, _ = f.measured()
        connected = self.connected
        seq = ub.SEQ_NAMES[f.seq] if 0 <= f.seq < len(ub.SEQ_NAMES) else f.seq
        return (f"platform {f.platform} | mode {ub.MODE_NAMES.get(f.mode, f.mode)} | sequencer {seq}\n"
                f"episode {f.episode} | step {f.sample}/{int(f.fields['PD-Episode-Steps'])} | "
                f"sigma {f.fields['DDPG-Noise']:.3f} | actor uploads {f.blocks.count(4)}\n"
                f"x {x:+.3f} m | theta {theta:+.2f} rad | iq_ref {f.iq_ref:+.2f} A | real time {self.realtime:.0f} %\n"
                f"JavaScope :{self.port} | block transfer :{self.block_port}"
                + ("" if connected else " | no client"))

    def _sync_viewer(self, now, alpha):
        if not self.viewer.is_running():
            self.viewer = None
            return
        self.viewer.sync(self.fake.plant.model, self.view.frame(alpha))
        if now - self._last_publish >= 0.1:
            self._last_publish = now
            self.viewer.send_to_viewer(self._snapshot(rows=np.asarray(self.history, float).reshape(-1, 5),
                                                      text=self.status_text()))

    # ---- lifecycle -------------------------------------------------------------------------

    def check(self):
        if self.error is not None:
            raise RuntimeError("fake UltraZohm failed") from self.error

    def close(self):
        self.stop_event.set()
        for thread in self.threads:
            if thread is not threading.current_thread():
                thread.join(timeout=3)
        for listener in (self.listener, self.block_listener):
            with contextlib.suppress(OSError):
                listener.close()
        if self.viewer is not None:
            with contextlib.suppress(Exception):
                self.viewer.close()
            self.viewer = None

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=11000, help="JavaScope device port")
    parser.add_argument("--block-port", type=int, default=11002, help="block transfer port (board: 1001)")
    parser.add_argument("--http-port", type=int, default=8080, help="MuJoCo Studio in the browser")
    parser.add_argument("--no-mujoco", action="store_true", help="no browser viewer")
    parser.add_argument("--randomize", action="store_true", help="sampled plant parameters instead of nominal")
    parser.add_argument("--seed", type=int, default=0)
    parser.add_argument("--speed", type=float, default=1.0, help="simulation speed relative to real time")
    parser.add_argument("--repo", type=Path, default=ROOT, help="checkout whose firmware headers define the wire IDs")
    parser.add_argument("--channel-mapping", type=Path, default=None, help="use this mapping JSON instead")
    parser.add_argument("--params", type=Path, default=None)
    parser.add_argument("--ready-file", type=Path, default=None, help="written once both ports listen")
    parser.add_argument("--duration", type=float, default=None)
    args = parser.parse_args(argv)
    P = params_module.load(args.params)
    pp = (plant_module.PlantParams.sample(P, np.random.default_rng(args.seed)) if args.randomize
          else plant_module.PlantParams.nominal(P))
    device = FakeDevice(P, mapping=load_mapping(args.repo, args.channel_mapping), host=args.host, port=args.port,
                        block_port=args.block_port, http_port=None if args.no_mujoco else args.http_port,
                        plant_params=pp, seed=args.seed, speed=args.speed, log=lambda m: print(m, flush=True))
    stop = threading.Event()
    signal.signal(signal.SIGTERM, lambda *_: stop.set())
    print(f"Fake UltraZohm: JavaScope {args.host}:{device.port}, block transfer {args.host}:{device.block_port}"
          + ("" if args.no_mujoco else f", MuJoCo Studio http://localhost:{args.http_port}"), flush=True)
    if args.ready_file:
        args.ready_file.write_text(json.dumps({"port": device.port, "block_port": device.block_port}))
    end = None if args.duration is None else time.monotonic() + args.duration
    try:
        while not stop.is_set() and (end is None or time.monotonic() < end):
            device.check()
            time.sleep(0.2)
    except KeyboardInterrupt:
        pass
    finally:
        device.close()
    device.check()


if __name__ == "__main__":
    main()
