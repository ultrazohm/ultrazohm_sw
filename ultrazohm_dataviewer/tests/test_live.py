"""Bounded live snapshots, worker recovery, and real ImGui panel rendering."""

import time
from dataclasses import replace
from types import SimpleNamespace

import numpy as np
import polars as pl
import pytest
from live_support import ports, wait_for

from ultrazohm_dataviewer.live import (
    LiveController,
    LiveSource,
    LiveUpdate,
    fuzzy_names,
    user_buttons,
)
from ultrazohm_dataviewer.panels.live import LiveWorkspace
from ultrazohm_dataviewer.sources import TimeShift, shift_time


def frame(start, stop):
    t = np.arange(start, stop, dtype=np.float64) * 0.001
    return pl.DataFrame(
        {
            "time": t,
            "status": np.ones(len(t), np.uint32),
            "a": np.sin(t).astype(np.float32),
            "b": np.cos(t).astype(np.float32),
        }
    )


class FakeClient:
    def __init__(self):
        self.end = 30
        self.generation = 0
        self.connected = True
        self.calls = []

    def status(self):
        return {
            "service_id": "test-service",
            "state": {
                "connected": self.connected,
                "platform_state": "idle",
                "device": "192.168.1.233:1000",
            },
            "data_options": {"buffer_samples": 100},
            "logging": {},
        }

    def catalog(self):
        return {
            "profile": {
                "observables": {"a": 1, "b": 2},
                "variables": {"setpoint": 4},
                "sample_period_us": 1000,
            }
        }

    def observables(self):
        return {"channels": [{"channel": 1, "name": "a"}, {"channel": 2, "name": "b"}]}

    def read_since(self, cursor=None, limit=100):
        first = max(0, self.end - 100)
        if cursor and (
            cursor["generation"] != self.generation or cursor["next_sample"] < first
        ):
            error = RuntimeError("expired cursor")
            error.code = "cursor_expired"
            raise error
        start = cursor["next_sample"] if cursor else first
        stop = min(start + limit, self.end)
        return SimpleNamespace(
            data=frame(start, stop),
            cursor={"next_sample": stop, "generation": self.generation},
            stop=stop,
            info={"run_id": "fake", "generation": self.generation},
        )

    def shutdown(self, *, service_id=None):
        self.calls.append(("shutdown",))
        return {"service_id": "test-service"}

    def stop(self):
        self.calls.append(("stop",))

    def set_variable(self, name, value):
        self.calls.append(("variable", name, value))
        raise RuntimeError("variable rejected")

    def set_observable(self, name, channel):
        self.calls.append(("observable", name, channel))
        self.generation += 1


def test_live_source_visible_downsampling_preserves_extrema():
    f = frame(0, 10000).with_columns(
        pl.when(pl.int_range(pl.len()) == 6543)
        .then(50.0)
        .otherwise(pl.col("a"))
        .cast(pl.Float32)
        .alias("a")
    )
    source = LiveSource(f)
    data = source.read_plot("a", 6.0, 7.0, 100)
    assert data.raw_count < 1100
    assert data.values.max() == 50
    assert len(data.time) <= 150
    shift = TimeShift(0.0, 10.0)
    shifted = source.read_plot("a", 16.0, 17.0, 100, offset=shift)
    np.testing.assert_array_equal(shifted.values, data.values)
    np.testing.assert_allclose(shift_time(shifted.time, shift), data.time + 10.0)
    assert source.metadata.identity != LiveSource(f).metadata.identity


def test_worker_incremental_bound_recovery_and_persistent_command_error():
    client = FakeClient()
    controller = LiveController(lambda endpoint: client, hz=100)
    try:
        controller.submit("attach", endpoint="127.0.0.1:19740")
        first = wait_for(lambda: controller.latest().source)
        assert first.metadata.rows == 30
        client.end = 80
        second = wait_for(
            lambda: s if (s := controller.latest().source).metadata.rows == 80 else None
        )
        assert first.metadata.rows == 30  # old display/analysis readers stay immutable
        assert second.time[-1] == pytest.approx(0.079)
        client.end = 500  # Advance beyond the retained window.
        recovered = wait_for(
            lambda: s if (s := controller.latest().source).time[-1] > 0.4 else None
        )
        assert recovered.metadata.rows == 100
        assert "resynchronized" in controller.latest().notice
        controller.submit("set_variable", name="setpoint", value=3.0)
        wait_for(lambda: "variable rejected" in controller.latest().error)
        revision = controller.latest().revision
        wait_for(lambda: controller.latest().revision >= revision + 4)
        assert "variable rejected" in controller.latest().error
        controller.submit("set_observable", name="b", channel=1)
        wait_for(lambda: controller.latest().epoch == ("fake", 1))
        assert not controller.latest().error
        controller.submit("detach")
        wait_for(lambda: not controller.latest().attached)
        assert client.connected  # detaching never sends device Stop or shutdown
    finally:
        controller.close()
    assert not controller.thread.is_alive()


@pytest.mark.parametrize(
    "error",
    [
        ConnectionRefusedError(111, "Connection refused"),
        RuntimeError("Connection refused (os error 111)"),
        RuntimeError("os error 10061"),
    ],
)
def test_disconnect_after_service_exit_releases_attachment(error):
    class ExitedClient(FakeClient):
        def shutdown(self, *, service_id=None):
            raise error

    controller = LiveController(lambda endpoint: ExitedClient(), hz=100)
    try:
        controller.submit("attach", endpoint="127.0.0.1:19740")
        wait_for(lambda: controller.latest().attached)
        controller.submit("shutdown")
        wait_for(lambda: not controller.latest().attached)
        update = controller.latest()
        assert not update.error
        assert not update.status
        assert "could not be confirmed" in update.notice
    finally:
        controller.close()


def test_disconnect_other_errors_preserve_attachment():
    class FailingClient(FakeClient):
        def shutdown(self, *, service_id=None):
            raise RuntimeError("request timed out")

    controller = LiveController(lambda endpoint: FailingClient(), hz=100)
    try:
        controller.submit("attach", endpoint="127.0.0.1:19740")
        wait_for(lambda: controller.latest().attached)
        controller.submit("shutdown")
        wait_for(lambda: "request timed out" in controller.latest().error)
        assert controller.latest().attached
    finally:
        controller.close()


def test_live_panels_follow_pause_freeze_and_generation(gui_frame, app_state):
    controller = LiveController(lambda endpoint: None)
    workspace = LiveWorkspace(controller)
    workspace.available = True
    try:
        source = LiveSource(frame(0, 5000))
        controller.update = LiveUpdate(
            1,
            status={
                "state": {"connected": True, "platform_state": "idle"},
                "data_options": {"buffer_samples": 100000},
                "logging": {"fast": {"phase": "idle"}, "slow": {"phase": "idle"}},
            },
            source=source,
            epoch=("run", 0),
            attached=True,
            catalog={
                "sample_period_us": 100.0,
                "observables": {"a": 1, "b": 2},
                "variables": {"setpoint": 4},
            },
            assignments=({"channel": 1, "name": "a"}, {"channel": 2, "name": "b"}),
        )
        workspace.pump()
        run = workspace.run
        workspace.state.cells[0].add((run.id, "a"))
        workspace.state.services.display.synchronous = True
        gui_frame(SimpleNamespace(render=workspace.render_data), app_state)
        gui_frame(
            SimpleNamespace(render=lambda state: workspace.render_control()), app_state
        )
        for _ in range(3):
            gui_frame(SimpleNamespace(render=workspace.render_plots), app_state)
        lo, hi = workspace.state.cells[0].x_lim
        assert hi == pytest.approx(4.999)
        assert hi - lo == pytest.approx(2.0)
        assert workspace.plots._last_points[0] > 0
        workspace.freeze(app_state)
        frozen = app_state.registry.runs[0]
        assert 1990 < frozen.n_rows < 2010
        old = frozen.time.copy()
        workspace.paused = True
        controller.update = replace(
            controller.update, revision=2, source=LiveSource(frame(1000, 6000))
        )
        workspace.pump()
        assert workspace.run.source is source
        workspace.paused = False
        controller.update = replace(controller.update, revision=3)
        workspace.pump()
        assert workspace.run.source is not source
        np.testing.assert_array_equal(frozen.time, old)
        controller.update = replace(controller.update, revision=4, epoch=("run", 1))
        workspace.pump()
        assert workspace.run.id == run.id
        assert workspace.state.cells[0].signals == [(run.id, "a")]
        controller.update = replace(
            controller.update, revision=5, epoch=("different-run", 0)
        )
        workspace.pump()
        assert workspace.run.id != run.id
        assert workspace.state.cells[0].signals == [(workspace.run.id, "a")]
    finally:
        workspace.close()


def test_fuzzy_observable_names():
    names = ["JSO_ISR_Period_us", "JSO_lifecheck", "JSO_ISR_ExecTime_us"]
    assert fuzzy_names(names, "isrper") == ["JSO_ISR_Period_us"]
    assert fuzzy_names(names, "LiFe") == ["JSO_lifecheck"]
    assert fuzzy_names(names, "xyz") == []


@pytest.fixture
def observable_picker(gui_frame, app_state, monkeypatch):
    from imgui_bundle import imgui

    workspace = LiveWorkspace(LiveController())
    workspace.update = LiveUpdate(1, attached=True)
    calls = []
    monkeypatch.setattr(
        workspace, "send", lambda operation, **kwargs: calls.append((operation, kwargs))
    )
    picker = SimpleNamespace(
        workspace=workspace, calls=calls, locked=False, opening=False, opened=False
    )
    picker.positions, picker.selected_visible = {}, False
    original_selectable = imgui.selectable

    def selectable(label, selected=False, *args, **kwargs):
        result = original_selectable(label, selected, *args, **kwargs)
        if label.startswith("channel_"):
            lo, hi = imgui.get_item_rect_min(), imgui.get_item_rect_max()
            picker.positions[label] = ((lo.x + hi.x) / 2, (lo.y + hi.y) / 2)
            if selected:
                picker.selected_visible = imgui.is_item_visible()
        return result

    monkeypatch.setattr(imgui, "selectable", selectable)
    profile = {"observables": {f"channel_{i:02d}": i for i in range(30)}}

    def render(state):
        if picker.opening:
            imgui.open_popup("Select observable")
            picker.opening = False
        workspace._observable_picker(profile, picker.locked)
        picker.opened = imgui.is_popup_open("Select observable")

    picker.frame = lambda: gui_frame(SimpleNamespace(render=render), app_state)

    def open_picker():
        workspace.query, workspace.selected_slot = "", 7
        picker.opening = True
        for _ in range(3):
            picker.frame()

    picker.open = open_picker

    def key(value):
        imgui.get_io().add_key_event(value, True)
        picker.frame()
        imgui.get_io().add_key_event(value, False)
        picker.frame()

    picker.key = key
    try:
        yield picker
    finally:
        workspace.close()


def test_observable_keyboard_navigation_and_filtering(observable_picker):
    from imgui_bundle import imgui

    picker = observable_picker
    picker.open()
    picker.key(imgui.Key.up_arrow)  # Clamp at the first result.
    assert picker.workspace._observable_index == 0
    picker.key(imgui.Key.down_arrow)
    picker.key(imgui.Key.down_arrow)
    picker.key(imgui.Key.up_arrow)
    picker.key(imgui.Key.enter)
    assert picker.calls == [("set_observable", {"name": "channel_01", "channel": 7})]
    assert not picker.opened
    picker.open()
    for _ in range(35):
        picker.key(imgui.Key.down_arrow)
    assert picker.workspace._observable_index == 29
    assert picker.selected_visible
    # Arrow navigation must leave the text field ready for further typing.
    imgui.get_io().add_input_characters_utf8("12")
    picker.frame()
    assert picker.workspace.query == "12"
    assert picker.workspace._observable_index == 0
    picker.key(imgui.Key.enter)
    assert picker.calls[-1] == ("set_observable", {"name": "channel_12", "channel": 7})
    assert not picker.opened
    picker.open()
    assert picker.workspace._observable_index == 0 and picker.selected_visible


def test_observable_picker_still_accepts_mouse_selection(observable_picker):
    from imgui_bundle import imgui

    picker = observable_picker
    picker.open()
    io = imgui.get_io()
    io.add_mouse_pos_event(*picker.positions["channel_02"])
    picker.frame()
    io.add_mouse_button_event(0, True)
    picker.frame()
    io.add_mouse_button_event(0, False)
    picker.frame()
    assert picker.calls == [("set_observable", {"name": "channel_02", "channel": 7})]
    assert not picker.opened


@pytest.mark.parametrize("blocked", ["empty", "logging", "detached"])
def test_observable_keyboard_empty_locked_and_escape(observable_picker, blocked):
    from imgui_bundle import imgui

    picker = observable_picker
    picker.locked = blocked == "logging"
    picker.workspace.update = replace(
        picker.workspace.update, attached=blocked != "detached"
    )
    picker.open()
    if blocked == "empty":
        imgui.get_io().add_input_characters_utf8("no match")
        picker.frame()
    picker.key(imgui.Key.down_arrow)
    picker.key(imgui.Key.enter)
    assert picker.opened and not picker.calls
    picker.key(imgui.Key.escape)
    assert not picker.opened and not picker.calls


def test_changed_observable_keeps_run_plots_and_unchanged_history():
    controller = LiveController(lambda _: None)
    workspace = LiveWorkspace(controller)
    try:
        original = frame(0, 30).with_columns(pl.col("a").alias("b"))
        controller.update = LiveUpdate(
            1,
            source=LiveSource(original),
            epoch=("run", 0),
            assignments=({"channel": 1, "name": "a"}, {"channel": 2, "name": "b"}),
        )
        workspace.pump()
        run = workspace.run
        cell = workspace.state.cells[0]
        cell.add((run.id, "a"))
        cell.add((run.id, "b"))
        cell.set_limits("x", 0.005, 0.025)
        changed = original.drop("a").with_columns(pl.lit(float("nan")).alias("c"))
        controller.update = replace(
            controller.update,
            revision=2,
            source=LiveSource(changed),
            epoch=("run", 1),
            assignments=({"channel": 1, "name": "c"}, {"channel": 2, "name": "b"}),
        )
        workspace.pump()
        assert workspace.run is run
        assert cell.signals == [(run.id, "c"), (run.id, "b")]
        assert cell.x_lim == (0.005, 0.025)
        _, values = run.read_window(["b", "c"], 0.0, 0.03)
        np.testing.assert_array_equal(values["b"], original["b"].to_numpy())
        assert np.isnan(values["c"]).all()
    finally:
        workspace.close()


def test_observable_refresh_catches_up_all_pages_before_publishing():
    class PagedClient(FakeClient):
        def status(self):
            return {**super().status(), "data_options": {"buffer_samples": 200_000}}

        def read_since(self, cursor=None, limit=100):
            if cursor and cursor["generation"] != self.generation:
                error = RuntimeError("generation changed")
                error.code = "cursor_expired"
                raise error
            start = cursor["next_sample"] if cursor else 0
            stop = min(start + limit, 150_000)
            data = frame(start, stop)
            if self.generation:
                data = data.drop("a").with_columns(pl.lit(float("nan")).alias("c"))
            return SimpleNamespace(
                data=data,
                cursor={"next_sample": stop, "generation": self.generation},
                stop=stop,
                info={"run_id": "fake", "generation": self.generation},
            )

    client = PagedClient()
    controller = LiveController(lambda _: client)
    try:
        controller._command("attach", {"endpoint": "fake"})
        controller._poll()
        controller._poll()
        original = controller.ring.snapshot()
        assert len(original["time"]) == 150_000
        controller._command("set_observable", {"channel": 1, "name": "c"})
        controller._poll()
        updated = controller.ring.snapshot()
        np.testing.assert_array_equal(updated["time"], original["time"])
        np.testing.assert_array_equal(updated["b"], original["b"])
        assert np.isnan(updated["c"]).all()
        assert "a" not in updated
        assert controller._epoch == ("fake", 1)
    finally:
        controller.close()


def test_variable_send_feedback_only_follows_successful_command():
    class Client(FakeClient):
        def set_variable(self, name, value):
            if value < 0:
                raise RuntimeError("send failed")

    controller = LiveController(lambda _: Client(), hz=100)
    try:
        controller.submit("attach", endpoint="fake")
        wait_for(lambda: controller.latest().attached)
        controller.submit("set_variable", name="setpoint", value=3.0)
        sent = wait_for(lambda: controller.latest().variable_sends.get("setpoint"))
        assert sent[1] == 3.0
        previous = controller.latest()
        controller.submit("set_variable", name="setpoint", value=-1.0)
        wait_for(lambda: "send failed" in controller.latest().error)
        assert controller.latest().variable_sends["setpoint"] == sent
        controller.submit("set_variable", name="setpoint", value=4.0)
        wait_for(
            lambda: controller.latest().variable_sends.get("setpoint", (0, 0))[1] == 4.0
        )
        assert previous.variable_sends["setpoint"] == sent
    finally:
        controller.close()


def test_attach_reports_mapping_mismatch_without_reconfiguring_service(tmp_path):
    import json

    client = FakeClient()
    controller = LiveController(lambda _: client)
    path = tmp_path / "generated.json"
    path.write_text(json.dumps({"observables": {"new_signal": 42}}))
    try:
        controller._command("attach", {"endpoint": "fake", "mapping": str(path)})
        assert controller.attached
        assert "different channel mapping" in controller._notice
        assert client.calls == []
        path.write_text(json.dumps(client.catalog()["profile"]))
        controller._command("attach", {"endpoint": "fake", "mapping": str(path)})
        assert "different channel mapping" not in controller._notice
    finally:
        controller.close()


@pytest.mark.parametrize(
    "device,ip,port,matches",
    [
        ("192.168.1.233:1000", "192.168.1.233", 1000, True),
        ("192.168.1.111:1000", "192.168.1.233", 1000, False),
        ("192.168.1.233:2000", "192.168.1.233", 1000, False),
        ("[::1]:1000", "0:0:0:0:0:0:0:1", 1000, True),
        ("", "192.168.1.233", 1000, False),
    ],
)
def test_connect_verifies_existing_device(device, ip, port, matches):
    class Client(FakeClient):
        def status(self):
            value = super().status()
            value["state"]["device"] = device
            return value

    controller = LiveController(lambda _: Client())
    try:
        controller.owned.endpoint = "fake"
        controller.owned.service_id = "test-service"
        controller.owned.process = SimpleNamespace(
            poll=lambda: None, wait=lambda **kwargs: 0
        )
        request = {"endpoint": "fake", "ip": ip, "port": port}
        if matches:
            controller._command("connect", request)
            assert controller.attached
        else:
            with pytest.raises(RuntimeError, match="Service is already connected"):
                controller._command("connect", request)
            assert not controller.attached
    finally:
        controller.close()


@pytest.mark.parametrize("script_busy", [False, True])
def test_commands_and_stop_run_while_poll_is_blocked(script_busy):
    import threading

    entered, release, stopped = threading.Event(), threading.Event(), threading.Event()

    class Client(FakeClient):
        def read_since(self, *args, **kwargs):
            entered.set()
            assert release.wait(5)
            return super().read_since(*args, **kwargs)

        def enable_control(self):
            self.calls.append(("enable_control",))

        def stop(self):
            super().stop()
            stopped.set()

    client = Client()
    workspace = LiveWorkspace(LiveController(lambda _: client, hz=100))
    controller = workspace.controller

    # A running process is unnecessary: exercise the same busy Stop path while
    # preserving ScriptRunner's real independent Stop thread and callback.
    class Process:
        def poll(self):
            return 0

    if script_busy:
        workspace.scripts.process = Process()
        workspace.scripts.endpoint = "fake"
    try:
        controller.submit("attach", endpoint="fake")
        assert entered.wait(3)
        # Polling is blocked in a data read; device commands are not.
        controller.submit("enable_control")
        wait_for(lambda: ("enable_control",) in client.calls)
        workspace.send("stop")
        assert stopped.wait(2)
        assert not release.is_set()
        release.set()
        wait_for(lambda: controller.latest().source)
        assert client.calls == [("enable_control",), ("stop",)]
        assert controller.commands.empty()
    finally:
        release.set()
        workspace.close()


def test_reset_during_blocked_poll_never_publishes_previous_session():
    import threading

    entered, release = threading.Event(), threading.Event()

    class Client(FakeClient):
        block = True

        def read_since(self, *args, **kwargs):
            if self.block:
                entered.set()
                assert release.wait(5)
            return super().read_since(*args, **kwargs)

    client = Client()
    controller = LiveController(lambda _: client, hz=100)
    try:
        controller.submit("attach", endpoint="fake")
        assert entered.wait(3)
        controller.submit("shutdown")
        wait_for(
            lambda: ("shutdown",) in client.calls and not controller.latest().attached
        )
        release.set()
        time.sleep(0.1)
        latest = controller.latest()
        assert latest.source is None and latest.epoch is None
        # A later attach starts from an empty ring, not the discarded page.
        client.block = False
        controller.submit("attach", endpoint="fake")
        source = wait_for(lambda: controller.latest().source)
        assert source.metadata.rows == 30
    finally:
        release.set()
        controller.close()
    assert not controller.thread.is_alive()
    assert not controller.poll_thread.is_alive()


def test_stop_follows_inflight_control_and_cancels_next_command():
    import threading

    entered, release, stopped = threading.Event(), threading.Event(), threading.Event()

    class Client(FakeClient):
        def enable_system(self):
            entered.set()
            assert release.wait(5)
            self.calls.append(("enable_system",))

        def enable_control(self):
            self.calls.append(("enable_control",))

        def stop(self):
            super().stop()
            stopped.set()

    client = Client()
    controller = LiveController(lambda _: client, hz=100)
    try:
        controller.submit("attach", endpoint="fake")
        wait_for(lambda: controller.latest().attached)
        controller.submit("enable_system")
        assert entered.wait(3)
        controller.submit("enable_control")
        controller.cancel_pending_commands()
        stopper = threading.Thread(target=controller.send_stop)
        stopper.start()
        assert not stopped.wait(0.05)
        release.set()
        assert stopped.wait(2)
        stopper.join()
        assert client.calls == [("enable_system",), ("stop",)]
    finally:
        release.set()
        controller.close()


def test_script_start_cancels_queue_and_rejects_inflight_command(monkeypatch, tmp_path):
    controller = LiveController(lambda _: FakeClient())
    workspace = LiveWorkspace(controller)
    started = []
    monkeypatch.setattr(
        workspace.scripts, "start", lambda *args, **kwargs: started.append(args)
    )
    try:
        controller._command("attach", {"endpoint": "fake"})
        controller._publish()
        workspace.pump()
        controller.commands.put((controller._command_generation, "enable_system", {}))
        with controller._command_lock:
            with pytest.raises(RuntimeError, match="still running"):
                workspace._start_script(tmp_path / "script.py", "fake")
            assert not started
            assert controller.commands.empty()
        workspace._start_script(tmp_path / "script.py", "fake")
        assert len(started) == 1
    finally:
        workspace.close()


def test_close_waits_for_stop_without_script_or_logging_changes():
    import threading

    entered, release = threading.Event(), threading.Event()

    class Client(FakeClient):
        def stop(self):
            entered.set()
            assert release.wait(5)
            super().stop()

    client = Client()
    controller = LiveController(lambda _: client)
    controller._command("attach", {"endpoint": "fake"})
    closer = threading.Thread(target=controller.close)
    closer.start()
    try:
        assert entered.wait(2)
        assert closer.is_alive()
    finally:
        release.set()
        closer.join(3)
    assert not closer.is_alive()
    assert client.calls == [("stop",)]
    controller.close()  # Idempotent shutdown sends Stop once.
    assert client.calls == [("stop",)]


@pytest.mark.parametrize("disconnect_first", [False, True])
def test_viewer_owned_service_finalizes_and_exits_on_close(tmp_path, disconnect_first):
    """Exercise the actual wheel/IPC and detached service against the simulator."""
    import socket
    import subprocess
    import sys
    from pathlib import Path

    native = pytest.importorskip("ultrazohm_cli")
    root = Path(__file__).resolve().parents[2]
    device_port, service_port = ports()
    simulator = subprocess.Popen(
        [
            sys.executable,
            str(root / "javascope/test_server.py"),
            "--host",
            "127.0.0.1",
            "--port",
            str(device_port),
            "--sample-rate",
            "10000",
        ],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )
    controller = LiveController(hz=30)
    client = native.Client(f"127.0.0.1:{service_port}")
    try:

        def ready():
            try:
                with socket.create_connection(("127.0.0.1", device_port), timeout=0.1):
                    return True
            except OSError:
                return False

        wait_for(ready)
        controller.submit(
            "connect",
            endpoint=client.endpoint,
            ip="127.0.0.1",
            port=device_port,
            output=str(tmp_path / "recording"),
        )
        wait_for(lambda: controller.latest().source, seconds=12)
        catalog = controller.latest().catalog
        # One assignment row per firmware channel (JS_CHANNELS of the checkout).
        assert len(controller.latest().assignments) == catalog["channels"]
        assert len(catalog["observables"]) > 20
        generation = controller.latest().epoch
        controller.submit("set_observable", name="JSO_lifecheck", channel=1)
        wait_for(
            lambda: (
                controller.latest().epoch != generation and controller.latest().source
            )
        )
        for operation in ("enable_system", "enable_control", "stop"):
            completed = controller.latest().completed_commands
            controller.submit(operation)
            wait_for(
                lambda completed=completed: (
                    controller.latest().completed_commands > completed
                )
            )
        controller.submit("button", number=1)
        variable = next(iter(controller.latest().catalog["variables"]))
        controller.submit("set_variable", name=variable, value=1.25)
        controller.submit("start_logging")
        wait_for(
            lambda: (
                controller.latest()
                .status.get("logging", {})
                .get("fast", {})
                .get("phase")
                == "recording"
            )
        )
        controller.submit("set_observable", name="JSO_lifecheck", channel=2)
        wait_for(lambda: "logging" in controller.latest().error)
        before = client.status()["state"]["samples"]
        wait_for(lambda: client.status()["state"]["samples"] > before + 1500)
        if disconnect_first:
            controller.submit("shutdown")
            wait_for(
                lambda: (
                    controller.owned.process.poll() == 0
                    and not controller.latest().activity
                )
            )
            assert not controller.stop_event.is_set()
        else:
            controller.close()
        assert controller.owned.process.poll() == 0
        import json

        end = json.loads((tmp_path / "recording/run.json").read_text())["end"]
        assert end["complete"]
        recorded = pl.read_parquet(tmp_path / "recording/data.parquet")
        assert recorded.height > 1000
        assert "JSO_lifecheck" in recorded.columns
        import json

        events = [
            json.loads(line)
            for line in (tmp_path / "recording/commands.jsonl").read_text().splitlines()
        ]
        text = json.dumps(events)
        for operation in (
            "enable_system",
            "enable_control",
            "stop",
            "button",
            "set_variable",
            "shutdown",
        ):
            assert operation in text
        if disconnect_first:
            controller.submit(
                "connect",
                endpoint=client.endpoint,
                ip="127.0.0.1",
                port=device_port,
                output=str(tmp_path / "second-recording"),
            )
            wait_for(
                lambda: controller.latest().attached and controller.latest().source,
                seconds=12,
            )
            controller.close()
            assert controller.owned.process.poll() == 0
    finally:
        controller.close()
        if controller.owned.process is not None:
            try:
                client.shutdown()
                controller.owned.process.wait(timeout=15)
            except (OSError, RuntimeError, subprocess.TimeoutExpired):
                controller.owned.process.terminate()
                controller.owned.process.wait(timeout=5)
        simulator.terminate()
        simulator.wait(timeout=5)


def test_follow_preserves_background_y_fit(gui_frame, app_state):
    workspace = LiveWorkspace(LiveController())
    try:
        source = LiveSource(
            frame(0, 5000).with_columns(pl.lit(100.0, dtype=pl.Float32).alias("b"))
        )
        original = source.read_plot

        def slow_plot(*args, **kwargs):
            time.sleep(0.03)
            return original(*args, **kwargs)

        source.read_plot = slow_plot
        workspace.controller.update = LiveUpdate(1, source=source, epoch=("run", 0))
        workspace.pump()
        workspace.state.cells[0].add((workspace.run.id, "b"))
        for _ in range(14):
            gui_frame(SimpleNamespace(render=workspace.render_plots), app_state)
            time.sleep(0.01)
        lo, hi = workspace.state.cells[0].y_lim
        assert lo <= 100 < hi
    finally:
        workspace.close()


def test_connect_click_reports_progress_and_completion(
    gui_frame, app_state, monkeypatch, tmp_path
):
    import threading

    from imgui_bundle import imgui

    gate = threading.Event()

    class SlowClient(FakeClient):
        def catalog(self):
            gate.wait(timeout=3)
            return super().catalog()

    controller = LiveController(lambda endpoint: SlowClient())
    controller.owned.endpoint = "127.0.0.1:19740"
    controller.owned.repo = tmp_path
    controller.owned.service_id = "test-service"
    controller.owned.process = SimpleNamespace(
        poll=lambda: None, wait=lambda **kwargs: 0
    )
    workspace = LiveWorkspace(controller)
    workspace.repo, workspace.mapping = str(tmp_path), "mapping.json"
    workspace.available = True
    try:
        # Exercise the actual panel's Connect handler, with slow startup IO.
        with monkeypatch.context() as patch:
            patch.setattr(
                imgui, "button", lambda label, *args, **kwargs: label == "Connect"
            )
            gui_frame(SimpleNamespace(render=workspace.render_data), app_state)
        assert workspace.pending_message == "Connecting…"
        wait_for(
            lambda: controller.latest().activity == "Reading service configuration…"
        )
        workspace.pump(app_state)
        assert workspace.update.activity
        assert workspace.update.completed_commands == 0
        assert "Reading service configuration" in app_state.console.as_text()
        gui_frame(SimpleNamespace(render=workspace.render_data), app_state)
        gate.set()
        wait_for(
            lambda: (
                controller.latest().completed_commands == 1
                and controller.latest().source
            )
        )
        workspace.pump(app_state)
        assert not workspace.pending_message
        assert not workspace.update.activity
        assert workspace.update.status["state"]["connected"]
        assert "Attached to acquisition service" in app_state.console.as_text()
        gui_frame(SimpleNamespace(render=workspace.render_data), app_state)
    finally:
        gate.set()
        workspace.close()


def test_connect_failure_clears_busy_and_reports_error(gui_frame, app_state, tmp_path):
    class BrokenClient(FakeClient):
        def catalog(self):
            raise RuntimeError("incompatible service version")

    workspace = LiveWorkspace(LiveController(lambda endpoint: BrokenClient()))
    workspace.repo, workspace.mapping = str(tmp_path), "mapping.json"
    workspace.controller.owned.endpoint = workspace.endpoint
    workspace.controller.owned.service_id = "test-service"
    workspace.controller.owned.process = SimpleNamespace(
        poll=lambda: None, wait=lambda **kwargs: 0
    )
    workspace.available = True
    try:
        workspace.send(
            "connect",
            endpoint=workspace.endpoint,
            ip=workspace.ip,
            port=workspace.port,
            output=workspace.output,
        )
        wait_for(lambda: workspace.controller.latest().completed_commands == 1)
        workspace.pump(app_state)
        assert not workspace.pending_message
        assert not workspace.update.activity
        assert "incompatible service version" in workspace.update.error
        assert "ERROR" in app_state.console.as_text()
        gui_frame(SimpleNamespace(render=workspace.render_data), app_state)
    finally:
        workspace.close()


@pytest.mark.parametrize(
    "capacity,period,maximum",
    [(300_000, 100.0, 30.0), (3_000_000, 10.0, 30.0), (5000, 100.0, 0.5)],
)
def test_time_depth_tracks_service_capacity(
    gui_frame, app_state, monkeypatch, capacity, period, maximum
):
    from imgui_bundle import imgui

    workspace = LiveWorkspace(LiveController())
    try:
        workspace.controller.update = LiveUpdate(
            1,
            status={"data_options": {"buffer_samples": capacity}},
            catalog={"sample_period_us": period},
        )
        workspace.pump()
        seen = []

        def slider(label, value, minimum, upper, *args, **kwargs):
            seen.append(upper)
            return False, value

        monkeypatch.setattr(imgui, "slider_float", slider)
        workspace.window_seconds = 45.0
        gui_frame(SimpleNamespace(render=workspace.render_plots), app_state)
        assert seen[-1] == pytest.approx(maximum)
        assert workspace.window_seconds == pytest.approx(maximum)
        workspace.window_seconds = 0.2
        gui_frame(SimpleNamespace(render=workspace.render_plots), app_state)
        assert workspace.window_seconds == pytest.approx(0.2)
    finally:
        workspace.close()


def test_large_ring_uses_bounded_transfer_pages():
    class LargeRingClient(FakeClient):
        def __init__(self):
            super().__init__()
            self.limits = []

        def status(self):
            result = super().status()
            result["data_options"]["buffer_samples"] = 3_000_000
            return result

        def read_since(self, cursor=None, limit=100):
            self.limits.append(limit)
            return super().read_since(cursor, limit)

    client = LargeRingClient()
    controller = LiveController(lambda endpoint: client)
    try:
        controller.submit("attach", endpoint="127.0.0.1:19740")
        wait_for(lambda: controller.latest().source)
        assert client.limits
        assert max(client.limits) == 100_000
    finally:
        controller.close()


def test_native_wheel_zoom_pan_inspect_and_resume(gui_frame, app_state):
    from imgui_bundle import imgui, implot

    workspace = LiveWorkspace(LiveController())
    workspace.state.services.display.synchronous = True
    geometry = {}
    original = workspace.plots._time_series_input

    def capture(state, index, cell, lo, hi):
        geometry["pos"] = implot.get_plot_pos()
        geometry["size"] = implot.get_plot_size()
        original(state, index, cell, lo, hi)

    workspace.plots._time_series_input = capture
    panel = SimpleNamespace(render=workspace.render_plots)

    def render():
        workspace.pump()
        gui_frame(panel, app_state)

    try:
        workspace.controller.update = LiveUpdate(
            1, source=LiveSource(frame(0, 10000)), epoch=("run", 0)
        )
        workspace.pump()
        workspace.state.cells[0].add((workspace.run.id, "a"))
        workspace.state.cells[0].add((workspace.run.id, "b"))
        workspace.state.cells[0].set_secondary((workspace.run.id, "b"), True)
        for _ in range(3):
            render()
        before = workspace.state.cells[0].x_lim
        before_y = workspace.state.cells[0].y_lim
        before_y2 = workspace.state.cells[0].y2_lim
        pos, size = geometry["pos"], geometry["size"]
        x, y = pos.x + size.x * 0.6, pos.y + size.y * 0.5
        io = imgui.get_io()
        io.add_mouse_pos_event(x, y)
        render()
        io.add_mouse_wheel_event(0.0, 1.0)
        render()
        assert workspace.follow and not workspace.paused
        assert workspace.window_seconds < before[1] - before[0]
        zoom_y = workspace.state.cells[0].y_lim
        zoom_y2 = workspace.state.cells[0].y2_lim
        assert zoom_y[1] - zoom_y[0] < before_y[1] - before_y[0]
        assert zoom_y2 == pytest.approx(
            before_y2
        )  # Native wheel acts on the primary Y axis.
        depth = workspace.window_seconds
        # New samples arrive; the zoomed duration stays fixed at the newest sample.
        workspace.controller.update = replace(
            workspace.controller.update,
            revision=2,
            source=LiveSource(frame(1000, 11000)),
        )
        render()
        lo, hi = workspace.state.cells[0].x_lim
        assert hi == pytest.approx(10.999)
        assert hi - lo == pytest.approx(depth)
        io.add_mouse_button_event(implot.get_input_map().pan, True)
        render()
        io.add_mouse_pos_event(x + 140, y)
        render()
        io.add_mouse_button_event(implot.get_input_map().pan, False)
        render()
        assert not workspace.follow and workspace.paused
        held = workspace.run.source
        held_limits = workspace.state.cells[0].x_lim
        workspace.controller.update = replace(
            workspace.controller.update,
            revision=3,
            source=LiveSource(frame(2000, 12000)),
        )
        render()
        assert workspace.run.source is held
        assert workspace.state.cells[0].x_lim == pytest.approx(held_limits)
        workspace.resume_live()
        render()
        assert workspace.follow and not workspace.paused
        assert workspace.run.source is not held
        assert workspace.state.cells[0].x_lim[1] == pytest.approx(11.999)
    finally:
        workspace.close()


@pytest.mark.parametrize("linked", [False, True])
@pytest.mark.parametrize(
    "action", ["checkbox", "toolbar", "popup", "double-click", "double-click-axis"]
)
def test_reset_or_follow_checkbox_resumes_newest_live_samples(
    gui_frame, app_state, monkeypatch, linked, action
):
    from imgui_bundle import imgui, implot

    imgui.get_io().display_size = imgui.ImVec2(1400, 1100)
    workspace = LiveWorkspace(LiveController())
    workspace.state.services.display.synchronous = True
    workspace.state.set_grid(2, 1)
    workspace.state.link_x = linked
    geometry, controls = {}, {}
    panel = SimpleNamespace(render=workspace.render_plots)

    def render():
        workspace.pump()
        gui_frame(panel, app_state)

    def capture_control(kind, original):
        def control(label, *args, **kwargs):
            assert label not in ("Inspect", "Resume live")
            result = original(label, *args, **kwargs)
            if label in ("Follow live", "Reset view"):
                lo, hi = imgui.get_item_rect_min(), imgui.get_item_rect_max()
                controls[kind] = ((lo.x + hi.x) / 2, (lo.y + hi.y) / 2)
            return result

        return control

    original_popup = workspace.plots._plot_popup

    def popup(state, index, cell):
        geometry[index] = (implot.get_plot_pos(), implot.get_plot_size())
        original_popup(state, index, cell)

    monkeypatch.setattr(workspace.plots, "_plot_popup", popup)
    for kind, name in [
        ("checkbox", "checkbox"),
        ("toolbar", "button"),
        ("popup", "small_button"),
    ]:
        monkeypatch.setattr(imgui, name, capture_control(kind, getattr(imgui, name)))
    try:
        source = LiveSource(frame(0, 10000))
        workspace.controller.update = LiveUpdate(1, source=source, epoch=("run", 0))
        workspace.pump()
        for cell in workspace.state.cells:
            cell.add((workspace.run.id, "a"))
            cell.add((workspace.run.id, "b"))
            cell.set_secondary((workspace.run.id, "b"), True)
        for _ in range(3):
            render()
        workspace.inspect()
        workspace.window_seconds = 1.25
        for index, cell in enumerate(workspace.state.cells, 1):
            workspace.state.set_plot_x_limits(index, 2.0, 3.25)
            cell.set_limits("y", 500.0, 600.0)
            cell.set_limits("y2", 700.0, 800.0)
        latest = LiveSource(frame(2000, 12000))
        workspace.controller.update = replace(
            workspace.controller.update, revision=2, source=latest
        )
        for _ in range(3):
            render()
        assert workspace.run.source is source
        assert workspace.paused and not workspace.follow

        io = imgui.get_io()
        if action in ("checkbox", "toolbar"):
            io.add_mouse_pos_event(*controls[action])
        else:
            pos, size = geometry[1]
            io.add_mouse_pos_event(
                pos.x + size.x * 0.6,
                pos.y + size.y + 8
                if action == "double-click-axis"
                else pos.y + size.y * 0.4,
            )
        render()
        if action == "popup":
            io.add_mouse_button_event(implot.get_input_map().menu, True)
            render()
            io.add_mouse_button_event(implot.get_input_map().menu, False)
            for _ in range(3):
                render()
            io.add_mouse_pos_event(*controls["popup"])
            render()
        for _ in range(2 if action.startswith("double-click") else 1):
            io.add_mouse_button_event(0, True)
            render()
            # Holding the second click must not cancel the reset's Y fits.
            for _ in range(2):
                render()
            io.add_mouse_button_event(0, False)
            render()
        for _ in range(4):
            render()

        assert (
            workspace.follow and not workspace.paused and workspace.state.following_live
        )
        assert workspace.run.source is latest
        assert workspace.window_seconds == pytest.approx(1.25)
        for index, cell in enumerate(workspace.state.cells):
            assert cell.x_lim == pytest.approx((10.749, 11.999))
            if action != "checkbox" and (index == 1 or action == "toolbar"):
                assert -2 < cell.y_lim[0] < cell.y_lim[1] < 2
                assert -2 < cell.y2_lim[0] < cell.y2_lim[1] < 2
            else:
                assert cell.y_lim == (500.0, 600.0)
                assert cell.y2_lim == (700.0, 800.0)
        workspace.controller.update = replace(
            workspace.controller.update,
            revision=3,
            source=LiveSource(frame(3000, 13000)),
        )
        render()
        assert all(
            cell.x_lim == pytest.approx((11.749, 12.999))
            for cell in workspace.state.cells
        )
    finally:
        workspace.close()


def test_native_box_selection_enters_inspect(gui_frame, app_state):
    from imgui_bundle import imgui, implot

    workspace = LiveWorkspace(LiveController())
    workspace.state.services.display.synchronous = True
    geometry = {}
    original = workspace.plots._time_series_input

    def capture(state, index, cell, lo, hi):
        geometry["pos"], geometry["size"] = (
            implot.get_plot_pos(),
            implot.get_plot_size(),
        )
        original(state, index, cell, lo, hi)

    workspace.plots._time_series_input = capture
    panel = SimpleNamespace(render=workspace.render_plots)
    try:
        workspace.controller.update = LiveUpdate(
            1, source=LiveSource(frame(0, 10000)), epoch=("run", 0)
        )
        workspace.pump()
        workspace.state.cells[0].add((workspace.run.id, "a"))
        for _ in range(3):
            gui_frame(panel, app_state)
        pos, size = geometry["pos"], geometry["size"]
        io = imgui.get_io()
        io.add_mouse_pos_event(pos.x + size.x * 0.2, pos.y + size.y * 0.2)
        gui_frame(panel, app_state)
        io.add_mouse_wheel_event(0.0, 1.0)
        gui_frame(panel, app_state)
        assert workspace.follow
        old_y = workspace.state.cells[0].y_lim
        io.add_key_event(imgui.Key.mod_shift, True)
        io.add_mouse_button_event(1, True)
        gui_frame(panel, app_state)
        io.add_mouse_pos_event(pos.x + size.x * 0.6, pos.y + size.y * 0.7)
        gui_frame(panel, app_state)
        io.add_mouse_button_event(1, False)
        io.add_key_event(imgui.Key.mod_shift, False)
        gui_frame(panel, app_state)
        gui_frame(panel, app_state)
        assert not workspace.follow and workspace.paused
        new_y = workspace.state.cells[0].y_lim
        assert new_y == pytest.approx(
            old_y
        )  # Preserve native Shift selection constraints.
        lo, hi = workspace.state.cells[0].x_lim
        assert hi - lo < 1.5
        assert workspace.window_seconds == pytest.approx(hi - lo)
        depth = workspace.window_seconds
        workspace.resume_live()
        gui_frame(panel, app_state)
        lo, hi = workspace.state.cells[0].x_lim
        assert hi - lo == pytest.approx(depth)
        assert hi == pytest.approx(workspace.run.source.metadata.time_range[1])
    finally:
        workspace.close()


def test_normal_box_zoom_keeps_follow_and_uses_normal_input_map(gui_frame, app_state):
    from imgui_bundle import imgui, implot

    workspace = LiveWorkspace(LiveController())
    workspace.state.services.display.synchronous = True
    fields = ("pan", "select", "select_mod", "select_cancel", "select_vert_mod", "fit")
    original_mapping = {name: getattr(implot.get_input_map(), name) for name in fields}
    geometry = {}
    original = workspace.plots._time_series_input

    def capture(state, index, cell, lo, hi):
        geometry["pos"], geometry["size"] = (
            implot.get_plot_pos(),
            implot.get_plot_size(),
        )
        assert {
            name: getattr(implot.get_input_map(), name) for name in fields
        } == original_mapping
        original(state, index, cell, lo, hi)

    workspace.plots._time_series_input = capture
    panel = SimpleNamespace(render=workspace.render_plots)

    def render():
        workspace.pump()
        gui_frame(panel, app_state)
        assert {
            name: getattr(implot.get_input_map(), name) for name in fields
        } == original_mapping

    try:
        workspace.controller.update = LiveUpdate(
            1, source=LiveSource(frame(0, 10000)), epoch=("run", 0)
        )
        workspace.pump()
        workspace.state.cells[0].add((workspace.run.id, "a"))
        for _ in range(3):
            render()
        cell = workspace.state.cells[0]
        before_x, before_y = cell.x_lim, cell.y_lim
        pos, size = geometry["pos"], geometry["size"]
        io = imgui.get_io()
        io.add_mouse_pos_event(pos.x + size.x * 0.2, pos.y + size.y * 0.2)
        render()
        io.add_mouse_button_event(implot.get_input_map().select, True)
        render()
        io.add_mouse_pos_event(pos.x + size.x * 0.6, pos.y + size.y * 0.7)
        render()
        assert workspace.follow and not workspace.paused
        held = workspace.run.source
        workspace.controller.update = replace(
            workspace.controller.update,
            revision=2,
            source=LiveSource(frame(1000, 11000)),
        )
        render()
        assert workspace.run.source is not held
        io.add_mouse_button_event(implot.get_input_map().select, False)
        render()
        render()
        assert workspace.follow and not workspace.paused
        assert cell.x_lim[1] - cell.x_lim[0] < 0.7 * (before_x[1] - before_x[0])
        assert cell.y_lim[1] - cell.y_lim[0] < 0.7 * (before_y[1] - before_y[0])
        assert cell.x_lim[1] == pytest.approx(10.999)
        depth = workspace.window_seconds
        workspace.controller.update = replace(
            workspace.controller.update,
            revision=3,
            source=LiveSource(frame(2000, 12000)),
        )
        render()
        assert cell.x_lim[1] == pytest.approx(11.999)
        assert cell.x_lim[1] - cell.x_lim[0] == pytest.approx(depth)
    finally:
        workspace.close()


def test_shift_wheel_inspects_with_normal_mouse_controls(gui_frame, app_state):
    from imgui_bundle import imgui, implot

    workspace = LiveWorkspace(LiveController())
    workspace.state.services.display.synchronous = True
    geometry = {}
    original = workspace.plots._time_series_input

    def capture(state, index, cell, lo, hi):
        geometry["pos"], geometry["size"] = (
            implot.get_plot_pos(),
            implot.get_plot_size(),
        )
        original(state, index, cell, lo, hi)

    workspace.plots._time_series_input = capture
    panel = SimpleNamespace(render=workspace.render_plots)
    try:
        workspace.controller.update = LiveUpdate(
            1, source=LiveSource(frame(0, 10000)), epoch=("run", 0)
        )
        workspace.pump()
        workspace.state.cells[0].add((workspace.run.id, "a"))
        for _ in range(3):
            gui_frame(panel, app_state)
        pos, size = geometry["pos"], geometry["size"]
        io = imgui.get_io()
        io.add_mouse_pos_event(pos.x + size.x * 0.5, pos.y + size.y * 0.5)
        gui_frame(panel, app_state)
        io.add_key_event(imgui.Key.mod_shift, True)
        io.add_mouse_wheel_event(0.0, 1.0)
        gui_frame(panel, app_state)
        io.add_key_event(imgui.Key.mod_shift, False)
        gui_frame(panel, app_state)
        assert not workspace.follow and workspace.paused
        held, limits = workspace.run.source, workspace.state.cells[0].x_lim
        workspace.controller.update = replace(
            workspace.controller.update,
            revision=2,
            source=LiveSource(frame(1000, 11000)),
        )
        workspace.pump()
        gui_frame(panel, app_state)
        assert workspace.run.source is held
        assert workspace.state.cells[0].x_lim == pytest.approx(limits)
    finally:
        workspace.close()


@pytest.mark.parametrize("attached", [False, True])
def test_close_shuts_down_owned_service_even_when_detached(attached):
    calls = []

    class Client:
        def status(self):
            return {"service_id": "test-service"}

        def stop(self):
            calls.append("stop")

        def shutdown(self, *, service_id=None):
            calls.append("shutdown")

    class Process:
        def poll(self):
            return None

        def wait(self, timeout=None):
            calls.append("wait")
            return 0

    controller = LiveController(lambda endpoint: Client())
    controller.owned.service_id = "test-service"
    controller.owned.process = Process()
    controller.endpoint = controller.owned.endpoint = "127.0.0.1:19740"
    controller.attached = attached
    controller._status = {"state": {"connected": True}}
    controller.close()
    assert calls == (["stop"] if attached else []) + ["shutdown", "wait"]
    controller.close()
    assert calls == (["stop"] if attached else []) + ["shutdown", "wait"]


def test_connect_rejects_external_service_without_changing_device():
    client = FakeClient()
    controller = LiveController(lambda _: client)
    with pytest.raises(RuntimeError, match="Existing service > Attach"):
        controller._command("connect", {"endpoint": "external"})
    assert not controller.attached
    assert client.calls == []
    controller.close()


@pytest.mark.parametrize("fail_stop", [False, True])
def test_close_handles_both_services_independently(fail_stop):
    calls = []

    class Client:
        def status(self):
            return {"service_id": "test-service"}

        def __init__(self, endpoint):
            self.endpoint = endpoint

        def stop(self):
            calls.append((self.endpoint, "stop"))
            if fail_stop:
                raise RuntimeError("stop failure")

        def shutdown(self, *, service_id=None):
            calls.append((self.endpoint, "shutdown"))

    class Process:
        def poll(self):
            return None

        def wait(self, timeout=None):
            calls.append(("owned", "wait"))
            return 1

    controller = LiveController(Client)
    controller.endpoint = "external"
    controller.owned.endpoint = "owned"
    controller.owned.service_id = "test-service"
    controller.owned.process = Process()
    controller.attached = True
    controller._status = {"state": {"connected": True}}
    controller.close()
    assert calls == [("external", "stop"), ("owned", "shutdown"), ("owned", "wait")]


def button_commands(count):
    """Command table of a mapping with `count` user buttons."""
    return {"Stop": 3, **{f"My_Button_{n}": 23 + n for n in range(1, count + 1)}}


def test_user_buttons_follow_the_service_mapping():
    standard = [(n, f"User {n}") for n in range(1, 9)]
    # Nothing attached yet, or a catalog without commands and captions.
    assert user_buttons({}) == standard
    assert user_buttons({"javascope": None, "commands": {}}) == standard
    assert user_buttons({"commands": button_commands(8)}) == standard
    # The mapping's My_Button_N commands define the buttons; captions follow slots.
    extended = user_buttons(
        {
            "commands": button_commands(12),
            "javascope": {
                "buttons": [
                    {"slot": 12, "label": "nn_finish"},
                    {"slot": 1, "label": "m1_enable"},
                    {"slot": 2, "label": None},
                    {"slot": 3, "label": ""},
                ]
            },
        }
    )
    assert [number for number, _ in extended] == list(range(1, 13))
    assert extended[:3] == [(1, "m1_enable"), (2, "User 2"), (3, "User 3")]
    assert extended[11] == (12, "nn_finish")
    assert user_buttons({"commands": button_commands(3)}) == standard[:3]
    assert user_buttons({"commands": {"Stop": 3}}) == []
    # Without commands, the captions say which buttons exist.
    assert user_buttons({"javascope": {"buttons": [{"slot": 1, "label": "A"}]}}) == [
        (1, "A")
    ]


@pytest.mark.parametrize("count", [8, 12, 3])
@pytest.mark.parametrize(
    "metadata",
    [
        None,
        {},
        {
            "buttons": [
                {"slot": 2, "label": "Calibrate"},
                {"slot": 1, "label": "Calibrate"},
                {"slot": 3, "label": None},
                {"slot": 4, "label": ""},
            ]
        },
    ],
)
def test_control_button_labels_preserve_slot_commands(
    gui_frame, app_state, monkeypatch, metadata, count
):
    from imgui_bundle import imgui

    controller = LiveController(lambda _: FakeClient())
    workspace = LiveWorkspace(controller)
    workspace.update = replace(
        workspace.update,
        attached=True,
        status={"state": {"connected": True}},
        catalog={"javascope": metadata, "commands": button_commands(count)},
    )
    labels, sent = [], []

    def click(label, *args, **kwargs):
        labels.append(label)
        return "###user_button_" in label

    monkeypatch.setattr(imgui, "button", click)
    monkeypatch.setattr(
        workspace, "send", lambda operation, **kwargs: sent.append((operation, kwargs))
    )
    try:
        gui_frame(
            SimpleNamespace(render=lambda _: workspace.render_control()), app_state
        )
        expected = ["Calibrate", "Calibrate"] if metadata else ["User 1", "User 2"]
        expected += [f"User {n}" for n in range(3, count + 1)]
        assert labels[3:] == [
            f"{label}###user_button_{n}" for n, label in enumerate(expected, 1)
        ]
        assert sent == [("button", {"number": n}) for n in range(1, count + 1)]
    finally:
        workspace.close()


# The status word reports buttons 1..8 only: further buttons (count 12) show no
# on/off state, and a mapping with fewer buttons (count 3) shows fewer indicators.
@pytest.mark.parametrize("count", [None, 8, 12, 3])
@pytest.mark.parametrize(
    "buttons,frames,attached,error,expected",
    [
        ([True] + [False] * 7, 1, True, "", ["ACT"] + ["—"] * 7),
        ([False] * 7 + [True], 1, True, "", ["—"] * 7 + ["ACT"]),
        ([False] * 8, 1, True, "", ["—"] * 8),
        ([True] * 8, 0, True, "", ["?"] * 8),
        ([True] * 8, 1, False, "", ["?"] * 8),
        ([True] * 8, 1, True, "Connection refused", ["?"] * 8),
    ],
)
def test_user_button_feedback_and_vertical_layout(
    gui_frame, app_state, monkeypatch, buttons, frames, attached, error, expected, count
):
    from imgui_bundle import imgui

    controller = LiveController(lambda _: FakeClient())
    workspace = LiveWorkspace(controller)
    workspace.update = replace(
        workspace.update,
        attached=attached,
        error=error,
        catalog={} if count is None else {"commands": button_commands(count)},
        status={
            "state": {
                "connected": True,
                "status": 0,
                "user_buttons": buttons,
                "frames": frames,
            }
        },
    )
    indicators, positions = [], []
    original_button = imgui.button
    original_disabled = imgui.text_disabled
    original_colored = imgui.text_colored

    def button(label, *args, **kwargs):
        if "###user_button_" in label:
            pos = imgui.get_cursor_screen_pos()
            positions.append((pos.x, pos.y))
        return original_button(label, *args, **kwargs)

    def disabled(text):
        indicators.append(text)
        original_disabled(text)

    def colored(color, text):
        if text == "ACT":
            indicators.append(text)
        original_colored(color, text)

    monkeypatch.setattr(imgui, "button", button)
    monkeypatch.setattr(imgui, "text_disabled", disabled)
    monkeypatch.setattr(imgui, "text_colored", colored)
    try:
        gui_frame(
            SimpleNamespace(render=lambda _: workspace.render_control()), app_state
        )
        shown = 8 if count is None else count
        assert indicators == expected[:shown]
        assert len(positions) == shown
        assert len({x for x, _ in positions}) == 1
        assert all(b[1] > a[1] for a, b in zip(positions, positions[1:], strict=False))
    finally:
        workspace.close()


def test_disconnect_button_requests_shutdown_and_keeps_viewer_open(
    gui_frame, app_state, monkeypatch
):
    from imgui_bundle import imgui

    controller = LiveController(lambda _: FakeClient())
    workspace = LiveWorkspace(controller)
    workspace.available = True
    workspace.update = replace(
        workspace.update, attached=True, status={"state": {"connected": True}}
    )
    sent = []
    monkeypatch.setattr(
        controller, "submit", lambda operation, **kwargs: sent.append(operation)
    )
    monkeypatch.setattr(
        imgui, "button", lambda label, *args, **kwargs: label == "Disconnect"
    )
    old_output = workspace.output
    try:
        gui_frame(SimpleNamespace(render=workspace.render_data), app_state)
        assert sent == ["shutdown"]
        assert workspace.output != old_output
        assert not controller.stop_event.is_set()
    finally:
        workspace.close()


def test_unused_controller_closes_without_optional_cli_wheel(monkeypatch):
    import sys

    monkeypatch.setitem(sys.modules, "ultrazohm_cli", None)
    controller = LiveController()
    controller.close()
    controller.close()
    assert controller.stop_event.is_set()


def test_startup_timeout_terminates_unresponsive_service(tmp_path, monkeypatch):
    import subprocess

    from ultrazohm_dataviewer import live

    class Hung:
        def __init__(self, *args, **kwargs):
            self.code, self.events = None, []

        def poll(self):
            return self.code

        def terminate(self):
            self.events.append("terminate")
            self.code = -15

        def wait(self, timeout=None):
            return self.code

    started = []
    monkeypatch.setattr(
        subprocess, "Popen", lambda *a, **k: started.append(Hung()) or started[-1]
    )
    clock = iter(range(0, 1000, 5))
    monkeypatch.setattr(live.time, "monotonic", lambda: next(clock))

    class Unreachable:
        def status(self):
            raise OSError("refused")

    controller = LiveController(client_factory=lambda endpoint: Unreachable())
    controller._make_client("127.0.0.1:1")
    with pytest.raises(RuntimeError, match="timed out"):
        controller._start_service(tmp_path / "session", "")
    assert started[0].events == ["terminate"]
    assert not controller.owned.running


def test_close_stops_replacement_at_owned_endpoint_without_shutting_it_down():
    from unittest.mock import Mock

    client = Mock()
    client.status.return_value = {"service_id": "replacement"}
    old_process = Mock()
    old_process.poll.return_value = None
    controller = LiveController(lambda endpoint: client)
    controller.endpoint = controller.owned.endpoint = "same-endpoint"
    controller.owned.process = old_process
    controller.owned.service_id = "original"
    controller.attached = True
    controller.close()
    client.stop.assert_called_once()
    client.shutdown.assert_not_called()
    old_process.terminate.assert_not_called()


def test_reconnect_refreshes_catalog_after_session_was_removed():
    class Client(FakeClient):
        connected = False

        def __init__(self):
            super().__init__()
            self.connected = False

        def status(self):
            value = super().status()
            value["session_id"] = "replacement" if self.connected else None
            return value

        def connect(self, ip, port):
            self.connected = True

    client = Client()
    controller = LiveController(lambda _: client)
    controller.owned.endpoint = "fake"
    controller.owned.service_id = "test-service"
    controller.owned.process = SimpleNamespace(poll=lambda: None, wait=lambda **kw: 0)
    try:
        controller._command(
            "connect", {"endpoint": "fake", "ip": "192.168.1.233", "port": 1000}
        )
        controller._poll()
        assert controller._catalog["observables"] == {"a": 1, "b": 2}
        assert controller._status["session_id"] == "replacement"
        assert controller._assignments
    finally:
        controller.close()


def test_session_refresh_retries_when_identity_changes_between_reads():
    from ultrazohm_dataviewer.live import ServiceSnapshot

    class Client(FakeClient):
        session = "old"

        def status(self):
            value = super().status()
            value["session_id"] = self.session
            return value

        def catalog(self):
            result = {"profile": {"session": self.session}}
            self.session = "new"
            return result

    snapshot = ServiceSnapshot.read(Client())
    assert snapshot.status["session_id"] == "new"
    assert snapshot.catalog["session"] == "new"


@pytest.mark.parametrize("failure", [False, True])
def test_attached_service_device_connect_never_launches_local_service(
    monkeypatch, failure
):
    client = FakeClient()
    client.connected = False

    def connect(ip, port):
        client.calls.append(("connect", ip, port))
        client.connected = True

    client.connect = connect
    controller = LiveController(lambda _: client)

    def unexpected_start(*args, **kwargs):
        pytest.fail("Connecting an attached service must not start a local service")

    monkeypatch.setattr(controller, "_start_service", unexpected_start)
    arguments = {"endpoint": "127.0.0.1:19742", "ip": "192.168.1.233", "port": 1000}
    try:
        controller.submit("attach", endpoint=arguments["endpoint"])
        wait_for(lambda: controller.latest().attached)
        assert not controller.latest().status["state"]["connected"]
        if failure:

            def unavailable():
                raise ConnectionRefusedError("remote service stopped")

            client.status = unavailable
            controller.submit("connect_device", **arguments)
            wait_for(lambda: controller.latest().completed_commands == 2)
            assert "remote service stopped" in controller.latest().error
            assert not client.calls
        else:
            controller.submit("connect_device", **arguments)
            wait_for(lambda: controller.latest().status["state"]["connected"])
            assert client.calls == [("connect", "192.168.1.233", 1000)]
            assert controller.latest().status["state"]["connected"]
            assert not controller.owned.owns(controller.endpoint)
    finally:
        controller.attached = False
        controller.close()


def test_attached_disconnected_panel_connects_device_without_local_repository(
    gui_frame, app_state, monkeypatch
):
    from imgui_bundle import imgui

    controller = LiveController(lambda _: FakeClient())
    controller.endpoint = "127.0.0.1:19742"
    workspace = LiveWorkspace(controller)
    workspace.available = True
    workspace.update = replace(
        workspace.update, attached=True, status={"state": {"connected": False}}
    )
    monkeypatch.setattr(LiveWorkspace, "repository_ready", property(lambda self: False))
    sent, labels = [], []
    monkeypatch.setattr(controller, "submit", lambda op, **kw: sent.append((op, kw)))

    def button(label, *args, **kwargs):
        labels.append(label)
        return label == "Connect device"

    monkeypatch.setattr(imgui, "button", button)
    try:
        gui_frame(SimpleNamespace(render=workspace.render_data), app_state)
        assert "Disconnect" not in labels
        assert sent == [
            (
                "connect_device",
                {
                    "endpoint": controller.endpoint,
                    "ip": workspace.ip,
                    "port": workspace.port,
                },
            )
        ]
        assert workspace.pending_message == "Connecting…"
    finally:
        workspace.close()
