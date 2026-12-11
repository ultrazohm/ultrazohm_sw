"""Real-time watch mode: one CpuPlant, MuJoCo Studio in the browser, live DataViewer stream.

``LiveWatch`` owns a single :class:`plant.CpuPlant` and a simulation thread that

* paces simulation time to wall-clock time (wall-clock debt, capped, like the motor-bench
  prototype's ``SampledStepControl``),
* runs the latest actor from ``policy_provider()`` every 10 ms agent step, plus optional
  exploration noise, exactly the contract's observation / action / episode definition,
* auto-resets episodes (800 steps or termination) with optionally randomised plant
  parameters,
* streams one DataViewer sample per agent step (``dataviewer_bridge``), and
* pushes the MuJoCo state to MuJoCo Studio's web viewer (``mujoco.studio.launch_web.launch``
  runs the viewer in its own daemon thread; this thread calls ``handle.sync`` itself), plus an
  ImGui panel with episode, return and x / theta / action plots.

Nothing here touches the training: ``policy_provider`` is polled (cheaply) for new weights.
"""


import math
import queue
import tempfile
import threading
import time
from collections import deque
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Callable

import numpy as np

from . import obs as obs_mod
from . import reward as reward_mod
from . import dataviewer_bridge as dvb

PolicyProvider = Callable[[], Any]

HISTORY_ROWS = 1500  # 15 s at the 100 Hz agent rate
POLICY_REFRESH_S = 0.5
MAX_DEBT_S = 0.05


# --------------------------------------------------------------------------- actor


def numpy_layers(source) -> list[tuple[np.ndarray, np.ndarray]]:
    """Normalise a policy source into uz_nn-ordered numpy layers [(W[in, out], b[out]), ...].

    Accepts a list of (W, b), a DDPG agent (via ``export.actor_layers``) or a dict with
    ``layers``.
    """
    if isinstance(source, dict) and "layers" in source:
        source = source["layers"]
    if isinstance(source, (list, tuple)) and source and isinstance(source[0], (list, tuple)):
        return [(np.asarray(w, np.float32), np.asarray(b, np.float32).reshape(-1)) for w, b in source]
    from . import export  # fork A: export.actor_layers(agent)

    return numpy_layers(export.actor_layers(source))


def actor_forward(layers, observation: np.ndarray) -> float:
    """ReLU hidden layers, tanh output (CONTRACT section 3 / firmware uz_nn)."""
    h = np.asarray(observation, np.float32)
    for i, (w, b) in enumerate(layers):
        h = h @ w + b
        h = np.tanh(h) if i == len(layers) - 1 else np.maximum(h, 0.0)
    return float(h.reshape(-1)[0])


def random_layers(P: dict, seed: int = 0, scale: float = 1.0) -> list[tuple[np.ndarray, np.ndarray]]:
    """Untrained actor (He-initialised) for smoke tests and `--random-actor`."""
    rng = np.random.default_rng(seed)
    sizes = P["network"]["actor_layers"]
    return [
        (
            (rng.standard_normal((n_in, n_out)) * scale * math.sqrt(2.0 / n_in)).astype(np.float32),
            np.zeros(n_out, np.float32),
        )
        for n_in, n_out in zip(sizes[:-1], sizes[1:])
    ]


class PolicyCache:
    """Polls ``policy_provider`` at most every POLICY_REFRESH_S and keeps numpy layers."""

    def __init__(self, provider: PolicyProvider | None):
        self.provider = provider
        self.layers = None
        self.callable: Callable | None = None
        self.last_poll = -1e9
        self.version = 0
        self.error = ""

    def refresh(self, now: float, force: bool = False) -> None:
        if self.provider is None or (not force and now - self.last_poll < POLICY_REFRESH_S):
            return
        self.last_poll = now
        try:
            source = self.provider()
        except Exception as exc:  # noqa: BLE001 - keep watching with the previous actor
            self.error = f"policy_provider failed: {exc}"
            return
        if source is None:
            return
        if callable(source) and not isinstance(source, (list, tuple, dict)) and not hasattr(source, "actor"):
            self.callable, self.layers = source, None
        else:
            try:
                layers = numpy_layers(source)
            except Exception as exc:  # noqa: BLE001
                self.error = f"cannot read actor: {exc}"
                return
            if self.layers is None or any(
                w.shape != w0.shape or not np.array_equal(w, w0) for (w, _), (w0, _) in zip(layers, self.layers)
            ):
                self.version += 1
            self.layers, self.callable = layers, None
        self.error = ""

    def __call__(self, observation: np.ndarray) -> float:
        if self.callable is not None:
            return float(np.asarray(self.callable(observation)).reshape(-1)[0])
        if self.layers is None:
            return 0.0
        return actor_forward(self.layers, observation)


# --------------------------------------------------------------------------- noise


class NoiseStream:
    """Per-episode exploration noise at the agent rate.

    ``source`` is a fork-A noise object (``.sample(n_steps)`` -> array, e.g. ``noise.Gaussian``
    or ``noise.Song``) or None. ``sigma_override`` (from the DataViewer / panel) >= 0 replaces it
    with gaussian noise of that sigma; < 0 restores the source.
    """

    def __init__(self, source=None, seed: int = 0):
        self.source = source
        self.sigma_override = -1.0
        self.rng = np.random.default_rng(seed)
        self.buffer = np.zeros(0)
        self.index = 0

    @property
    def sigma(self) -> float:
        if self.sigma_override >= 0:
            return self.sigma_override
        return float(getattr(self.source, "sigma", 0.0)) if self.source is not None else 0.0

    def new_episode(self, steps: int) -> None:
        if self.sigma_override >= 0:
            self.buffer = self.sigma_override * self.rng.standard_normal(steps)
        elif self.source is not None:
            self.buffer = np.asarray(self.source.sample(steps), dtype=np.float64).reshape(-1)
        else:
            self.buffer = np.zeros(steps)
        self.index = 0

    def next(self) -> float:
        if self.index >= len(self.buffer):
            return 0.0
        value = float(self.buffer[self.index])
        self.index += 1
        return value


# --------------------------------------------------------------------------- simulation


@dataclass
class EpisodeStats:
    episode: int = 0
    step: int = 0
    ret: float = 0.0
    last_return: float = float("nan")
    last_length: int = 0
    last_term: int = 0
    returns: deque = field(default_factory=lambda: deque(maxlen=200))


@dataclass(frozen=True)
class Command:
    kind: str  # "push", "reset", "randomize", "sigma", "iq_max", "enable"
    value: float = 0.0


class PendulumSim:
    """Agent-rate simulation of the contract episode on one CpuPlant (no threads, testable)."""

    def __init__(self, P: dict, policy: PolicyCache, noise: NoiseStream, *, randomize=False, seed=0):
        from . import plant  # fork A

        self.P = P
        self.plant_mod = plant
        self.policy = policy
        self.noise = noise
        self.randomize = randomize
        self.rng = np.random.default_rng(seed)
        self.dt = 1.0 / P["timing"]["agent_hz"]
        self.steps_per_episode = int(P["episode"]["steps"])
        self.iq_max = float(P["limits"]["iq_rl_max_A"])
        self.push_rad_s = 3.0
        self.enabled = True
        self.time = 0.0
        self.stats = EpisodeStats()
        self.params = plant.PlantParams.nominal(P)
        self.plant = plant.CpuPlant(P, self.params)
        self.model_changed = True
        self.row = np.zeros(len(dvb.SIGNALS))
        self._reset(randomize=False)

    # -- episode handling
    def _reset(self, randomize: bool) -> None:
        if randomize:
            self.params = self.plant_mod.PlantParams.sample(self.P, self.rng)
            if hasattr(self.plant, "set_params"):
                self.plant.set_params(self.params)  # same MjModel object: viewer keeps its model
            else:
                self.plant = self.plant_mod.CpuPlant(self.P, self.params)
                self.model_changed = True
        self.plant.reset(x=0.0, theta=np.pi, x_dot=0.0, theta_dot=0.0)
        self.a_prev = 0.0
        self.stats.step = 0
        self.stats.ret = 0.0
        self.stats.episode += 1
        self.noise.new_episode(self.steps_per_episode)

    def new_episode(self, randomize: bool | None = None) -> None:
        self._reset(self.randomize if randomize is None else randomize)

    def apply(self, command: Command) -> None:
        if command.kind == "push":
            self.plant.data.qvel[1] += command.value or self.push_rad_s
        elif command.kind == "reset":
            self.new_episode(randomize=False)
        elif command.kind == "randomize":
            self.new_episode(randomize=True)
        elif command.kind == "sigma":
            self.noise.sigma_override = float(command.value)
            self.noise.new_episode(max(1, self.steps_per_episode - self.stats.step))  # takes effect now
        elif command.kind == "iq_max" and 0.0 < command.value <= self.P["limits"]["phase_current_trip_A"]:
            self.iq_max = float(command.value)
        elif command.kind == "enable":
            self.enabled = bool(command.value)

    # -- one agent step
    def step(self) -> np.ndarray:
        P = self.P
        x, x_dot, theta, theta_dot = self.plant.state()
        o = obs_mod.observe(x, x_dot, theta, theta_dot, self.a_prev, P)
        actor = self.policy(o) if self.enabled else 0.0
        noise = self.noise.next() if self.enabled else 0.0
        a = float(np.clip(actor + noise, -1.0, 1.0)) if self.enabled else 0.0
        iq_ref = a * self.iq_max
        self.plant.step_agent(iq_ref)
        self.time += self.dt
        x2, x_dot2, theta2, theta_dot2 = self.plant.state()
        o2 = obs_mod.observe(x2, x_dot2, theta2, theta_dot2, a, P)
        r, done = reward_mod.reward(o, np.float32(a), o2, P)
        r, done = float(r), bool(done)
        st = self.stats
        st.step += 1
        st.ret += r
        term = 0
        if done:
            term = 1 if abs(x2) > P["limits"]["x_soft_m"] else 2
        iq = float(getattr(self.plant, "iq", iq_ref))
        values = self.row
        values[:] = 0.0
        for name, value in (
            ("time_s", self.time),
            ("lifecheck", (int(round(self.time / self.dt)) % 1000)),
            ("pd_sample", st.step),
            ("pd_episode", st.episode),
            ("pd_action", a),
            ("pd_actor", actor),
            ("pd_noise", noise),
            ("pd_sigma", self.noise.sigma),
            ("pd_term", term),
            ("pd_x", x2),
            ("pd_x_dot", x_dot2),
            ("pd_theta", theta2),
            ("pd_theta_dot", theta_dot2),
            ("pd_iq_ref", iq_ref),
            ("pd_iq", iq),
            ("pd_force", iq * self._force_per_amp()),
            ("reward", r),
            ("return", st.ret),
            ("last_return", st.last_return if math.isfinite(st.last_return) else 0.0),
            ("pd_upright", 0.5 * (1.0 + math.cos(theta2))),
        ):
            values[dvb.INDEX[name]] = value
        values[dvb.INDEX["pd_obs0"] : dvb.INDEX["pd_obs5"] + 1] = o
        self.a_prev = a
        if done or st.step >= self.steps_per_episode:
            st.last_return, st.last_length, st.last_term = st.ret, st.step, term
            st.returns.append(st.ret)
            self.new_episode()
        return values.copy()

    def _force_per_amp(self) -> float:
        kt = getattr(self.params, "kt", None) or getattr(self.params, "kt_Nm_per_A", None)
        return float(kt or self.P["motor"]["kt_Nm_per_A"]) * 2.0 / self.P["mechanics"]["pulley_diameter_m"]


# --------------------------------------------------------------------------- display smoothing


class SmoothView:
    """Display copy of the plant state, interpolated between agent steps.

    The plant advances in 10 ms agent steps; shown as they are, 100 Hz jumps on a ~60 fps browser
    look uneven. The viewer instead gets ``data`` with qpos interpolated between the last two
    agent steps (``frame(alpha)``, alpha = time since the newest step / dt): smooth motion for at
    most one agent step (10 ms) of extra display delay. The plant itself is never touched.
    """

    def __init__(self, model, data):
        import mujoco

        self._mujoco = mujoco
        self.model = model
        self.data = mujoco.MjData(model)
        self.prev = data.qpos.copy()
        self.cur = data.qpos.copy()
        self.stepped(data)

    def stepped(self, data) -> None:
        """Call after every agent step with the plant's data."""
        self.prev, self.cur = self.cur, data.qpos.copy()
        self.data.qvel[:] = data.qvel
        self.data.ctrl[:] = data.ctrl
        self.data.time = data.time

    def frame(self, alpha: float):
        a = min(max(float(alpha), 0.0), 1.0)
        self.data.qpos[:] = self.prev + a * (self.cur - self.prev)
        self._mujoco.mj_kinematics(self.model, self.data)
        return self.data


def thin(rows: np.ndarray, max_points: int = 300) -> np.ndarray:
    """Every n-th row so that a plot draws at most ``max_points`` (keeps the newest row)."""
    if len(rows) <= max_points:
        return rows
    stride = int(math.ceil(len(rows) / max_points))
    return rows[::-1][::stride][::-1]


VIEW_SYNC_S = 1.0 / 120.0


# --------------------------------------------------------------------------- studio plugins


def _studio():
    from mujoco.studio import app as studio_app
    from mujoco.studio import launch_web, messages, plugin, viewer_protocol

    return studio_app, launch_web, messages, plugin, viewer_protocol


def _make_plugins(command_queue: "queue.Queue[Command]"):
    """Create Studio plugin classes lazily (mujoco.studio import is heavy)."""
    studio_app, _launch_web, messages, plugin, _vp = _studio()
    from mujoco.studio.dear_imgui import dear_imgui as imgui
    from mujoco.studio.implot import implot

    @dataclass(frozen=True)
    class PanelCommand(messages.Event):
        kind: str
        value: float = 0.0

    @dataclass(frozen=True)
    class WatchSnapshot(messages.Snapshot):
        rows: np.ndarray
        status: str
        episode: int
        step: int
        ret: float
        last_return: float
        mean_return: float
        sigma: float
        policy_version: int
        enabled: bool
        realtime: float

    class WatchSimPlugin(plugin.SimPlugin):
        """Forwards panel buttons into the simulation thread's command queue."""

        @messages.handler
        def on_command(self, event: PanelCommand):
            try:
                command_queue.put_nowait(Command(event.kind, event.value))
            except queue.Full:
                pass

    class WatchPanel(plugin.ViewerPlugin):
        def __init__(self):
            self.rows = np.zeros((0, 7))
            self.info: WatchSnapshot | None = None
            self.sigma_input = 0.1
            self.push_input = 3.0
            self.window = 8.0

        @messages.handler
        def telemetry(self, event: WatchSnapshot):
            self.rows = event.rows
            self.info = event

        def plot(self, title, unit, series):
            rows = self.rows
            if not len(rows):
                return
            end = rows[-1, 0]
            start = max(0.0, end - self.window)
            rows = thin(rows[rows[:, 0] >= start])
            if implot.BeginPlot(title, imgui.Vec2(-1, 150)):
                implot.SetupAxes("time [s]", unit, 0, implot.AxisFlags.AutoFit)
                implot.SetupAxisLimits(implot.Axis.X1, start, max(end, start + 0.01), imgui.Cond.Always)
                for label, column in series:
                    implot.PlotLine(label, rows[:, 0].tolist(), rows[:, column].tolist())
                implot.EndPlot()

        @messages.handler
        def build_gui(self, _: messages.BuildGuiEvent):
            imgui.SetNextWindowSize(imgui.Vec2(520, 820), imgui.Cond.FirstUseEver)
            if imgui.Begin("Pendulum on cart - watch"):
                info = self.info
                if info is None:
                    imgui.TextUnformatted("Waiting for the simulation ...")
                else:
                    imgui.TextUnformatted(info.status)
                    imgui.TextUnformatted(
                        f"episode {info.episode} | step {info.step}/800 | return {info.ret:8.2f}"
                    )
                    imgui.TextUnformatted(
                        f"last return {info.last_return:8.2f} | mean(last 20) {info.mean_return:8.2f}"
                    )
                    imgui.TextUnformatted(
                        f"actor version {info.policy_version} | sigma {info.sigma:.3f} | "
                        f"real time {info.realtime:.0f} % | actor {'ON' if info.enabled else 'OFF (Stop)'}"
                    )
                _, self.sigma_input = imgui.SliderFloat("noise sigma", self.sigma_input, 0.0, 1.0, "%.2f")
                if imgui.Button("Apply sigma"):
                    self.viewer.send_to_sim(PanelCommand("sigma", self.sigma_input))
                imgui.SameLine()
                if imgui.Button("Training noise"):
                    self.viewer.send_to_sim(PanelCommand("sigma", -1.0))
                _, self.push_input = imgui.SliderFloat("push [rad/s]", self.push_input, -10.0, 10.0, "%.1f")
                if imgui.Button("Push pendulum"):
                    self.viewer.send_to_sim(PanelCommand("push", self.push_input))
                imgui.SameLine()
                if imgui.Button("New episode"):
                    self.viewer.send_to_sim(PanelCommand("reset"))
                imgui.SameLine()
                if imgui.Button("Randomised episode"):
                    self.viewer.send_to_sim(PanelCommand("randomize"))
                _, self.window = imgui.SliderFloat("history [s]", self.window, 1.0, 15.0, "%.0f")
                self.plot("Cart position", "m", [("x", 1)])
                self.plot("Pendulum angle", "rad", [("theta (0 = up)", 2)])
                self.plot("Action", "-", [("action", 3), ("actor", 4)])
                self.plot("Current", "A", [("iq", 5)])
                self.plot("Reward", "-", [("reward", 6)])
            imgui.End()

    return WatchSimPlugin, WatchPanel, WatchSnapshot, studio_app, PanelCommand


# --------------------------------------------------------------------------- live runner


class LiveWatch:
    """Threaded real-time runner; see module docstring. Use :func:`applications.pendulum.watch.start`."""

    def __init__(
        self,
        P: dict,
        policy_provider: PolicyProvider | None,
        *,
        noise=None,
        http_port: int | None = 8080,
        dataviewer: bool = True,
        dataviewer_port: int = 11000,
        catalog_port: int = 11001,
        randomize: bool = False,
        host: str = "0.0.0.0",
        seed: int = 0,
        output_dir: str | Path | None = None,
        speed: float = 1.0,
    ):
        self.P = P
        self.commands: queue.Queue[Command] = queue.Queue(256)
        self.policy = PolicyCache(policy_provider)
        self.policy.refresh(0.0, force=True)
        self.sim = PendulumSim(P, self.policy, NoiseStream(noise, seed), randomize=randomize, seed=seed)
        self.speed = float(speed)
        self.history: deque = deque(maxlen=HISTORY_ROWS)
        self.stop_event = threading.Event()
        self.error: BaseException | None = None
        self.realtime = 0.0
        self.server = self.bridge = None
        self.handle = None
        self.http_port = http_port
        self._tmp = None
        if dataviewer:
            directory = Path(output_dir) if output_dir else Path(self._tmpdir()) / "dataviewer"
            catalog = dvb.Catalog(self.sim.dt)
            self.server = dvb.DeviceServer(catalog, directory, host, dataviewer_port, catalog_port)
            self.bridge = dvb.DataViewerBridge(self.server)
        if http_port is not None:
            self._launch_viewer(http_port)
        self.thread = threading.Thread(target=self._run, name="pendulum-watch", daemon=True)
        self.thread.start()

    def _tmpdir(self) -> str:
        self._tmp = tempfile.TemporaryDirectory(prefix="pendulum-watch-")
        return self._tmp.name

    # -- viewer
    def _launch_viewer(self, port: int) -> None:
        WatchSimPlugin, WatchPanel, WatchSnapshot, studio_app, _ = _make_plugins(self.commands)
        _, launch_web, _, _, viewer_protocol = _studio()
        self._snapshot_cls = WatchSnapshot
        config = viewer_protocol.ViewerConfig(
            title="Pendulum on cart - watch", gfx="web", http_port=port, open_browser=False
        )
        self.handle = launch_web.launch(config, plugins=[studio_app.App(), WatchSimPlugin(), WatchPanel()])
        self.view = SmoothView(self.sim.plant.model, self.sim.plant.data)
        self.handle.set_model(self.sim.plant.model, data=self.view.data)
        self.sim.model_changed = False

    @property
    def status(self) -> str:
        parts = []
        if self.bridge is not None:
            parts.append(self.bridge.status)
        if self.policy.error:
            parts.append(self.policy.error)
        return " | ".join(parts) or "DataViewer disabled"

    # -- thread
    def _drain_commands(self) -> None:
        if self.bridge is not None:
            for command, value in self.bridge.poll():
                if command == dvb.COMMANDS["Stop"]:
                    self.sim.apply(Command("enable", 0.0))
                elif command == dvb.COMMANDS["Enable_Control"]:
                    self.sim.apply(Command("enable", 1.0))
                elif command == dvb.COMMANDS["Set_Send_Field_1"]:
                    self.sim.apply(Command("sigma", value))
                elif command == dvb.COMMANDS["Set_Send_Field_2"]:
                    self.sim.push_rad_s = float(value)
                elif command == dvb.COMMANDS["Set_Send_Field_3"]:
                    self.sim.apply(Command("iq_max", value))
                elif command == dvb.BUTTON_PUSH:
                    self.sim.apply(Command("push", 0.0))
                elif command == dvb.BUTTON_RESET:
                    self.sim.apply(Command("reset"))
                elif command == dvb.BUTTON_RANDOMIZE:
                    self.sim.apply(Command("randomize"))
            if not self.bridge.enabled and self.sim.enabled:
                self.sim.apply(Command("enable", 0.0))
        while True:
            try:
                self.sim.apply(self.commands.get_nowait())
            except queue.Empty:
                break

    def _run(self) -> None:
        dt = self.sim.dt
        debt = 0.0
        wall = time.monotonic()
        report_wall, report_sim = wall, self.sim.time
        last_publish = 0.0
        last_sync = 0.0
        try:
            while not self.stop_event.is_set():
                now = time.monotonic()
                debt = min(MAX_DEBT_S * max(1.0, self.speed), debt + (now - wall) * self.speed)
                wall = now
                self._drain_commands()
                self.policy.refresh(now)
                deadline = now + 0.008
                while debt >= dt and not self.stop_event.is_set():
                    row = self.sim.step()
                    debt -= dt
                    if self.handle is not None and not self.sim.model_changed:
                        self.view.stepped(self.sim.plant.data)
                    self.history.append(
                        (
                            row[dvb.INDEX["time_s"]],
                            row[dvb.INDEX["pd_x"]],
                            row[dvb.INDEX["pd_theta"]],
                            row[dvb.INDEX["pd_action"]],
                            row[dvb.INDEX["pd_actor"]],
                            row[dvb.INDEX["pd_iq"]],
                            row[dvb.INDEX["reward"]],
                        )
                    )
                    if self.bridge is not None:
                        self.bridge.sample(row)
                    if time.monotonic() >= deadline:
                        debt = min(debt, dt)
                        break
                if self.handle is not None:
                    if not self.handle.is_running():
                        self.handle = None
                    else:
                        plant = self.sim.plant
                        if self.sim.model_changed:
                            self.view = SmoothView(plant.model, plant.data)
                            self.handle.set_model(plant.model, data=self.view.data)
                            self.sim.model_changed = False
                        if now - last_sync >= VIEW_SYNC_S:
                            self.handle.sync(plant.model, self.view.frame(debt / dt))
                            last_sync = now
                        if now - last_publish >= 0.1:
                            self._publish(now)
                            last_publish = now
                if now - report_wall >= 0.5:
                    self.realtime = 100.0 * (self.sim.time - report_sim) / (now - report_wall)
                    report_wall, report_sim = now, self.sim.time
                time.sleep(0.001)
        except BaseException as exc:  # noqa: BLE001 - surfaced by stop()/check()
            self.error = exc

    def _publish(self, _now: float) -> None:
        st = self.sim.stats
        recent = list(st.returns)[-20:]
        self.handle.send_to_viewer(
            self._snapshot_cls(
                rows=np.asarray(self.history, dtype=float).reshape(-1, 7),
                status=self.status,
                episode=st.episode,
                step=st.step,
                ret=st.ret,
                last_return=st.last_return if math.isfinite(st.last_return) else 0.0,
                mean_return=float(np.mean(recent)) if recent else 0.0,
                sigma=self.sim.noise.sigma,
                policy_version=self.policy.version,
                enabled=self.sim.enabled,
                realtime=self.realtime,
            )
        )

    # -- public
    def check(self) -> None:
        if self.error is not None:
            raise RuntimeError("watch simulation thread failed") from self.error

    def is_running(self) -> bool:
        return self.thread.is_alive() and not self.stop_event.is_set()

    def stop(self) -> None:
        self.stop_event.set()
        if self.thread.is_alive() and threading.current_thread() is not self.thread:
            self.thread.join(timeout=5)
        if self.handle is not None:
            try:
                self.handle.close()
            except Exception:  # noqa: BLE001 - viewer already gone
                pass
            self.handle = None
        if self.server is not None:
            self.server.close()
            self.server = None
        if self._tmp is not None:
            self._tmp.cleanup()
            self._tmp = None
        self.check()

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.stop()
