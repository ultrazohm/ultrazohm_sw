"""Live controls and a dedicated workspace sharing the existing plot renderer."""

from __future__ import annotations

import importlib.util
import math
import time
from pathlib import Path
from queue import Empty

from imgui_bundle import em_size, imgui, implot

from ..flashing import restore_xsct, select_xsct, xsct_available
from ..live import (
    FEEDBACK_BUTTONS,
    LiveController,
    action_block_reason,
    fuzzy_names,
    new_output_directory,
    user_buttons,
)
from ..model import Signal
from ..scripting import ScriptRunner
from ..sources import SourceColumn, shift_time
from ..state import AppState
from .plots import PlotsPanel

try:
    from imgui_bundle import portable_file_dialogs as pfd
except ImportError:
    pfd = None

LIVE_SIGNAL_DND_TYPE = "UZ_LIVE_SIGNAL"


class LivePlotsPanel(PlotsPanel):
    def __init__(self, workspace=None):
        super().__init__(LIVE_SIGNAL_DND_TYPE)
        self.workspace = workspace
        self._axis_links = {}
        self._anchors = {}
        self._selection = None

    def _reset_view(self, state, plot_n):
        super()._reset_view(state, plot_n)
        if self.workspace is not None:
            self._selection = None

    def _apply_pending_limits(self, state, cell, data_min, data_max):
        if self.workspace is not None:
            implot.setup_axis_zoom_constraints(
                implot.ImAxis_.x1, 0.001, self.workspace.maximum_depth()
            )
        if not getattr(state, "following_live", False):
            return super()._apply_pending_limits(state, cell, data_min, data_max)
        # A moving X window must not cancel the renderer's asynchronous initial
        # Y fit. Keep fitting Y until samples arrive, then apply the live X range.
        limits = cell.pending_x_lim
        if self._selection is not None and self._selection["cell"] == id(cell):
            limits = self._selection["anchor"]
        cell.pending_x_lim = None
        super()._apply_pending_limits(state, cell, None, data_max)
        if limits is not None:
            self._anchors[id(cell)] = limits
            links = self._axis_links.setdefault(
                id(cell), (implot.BoxedValue(limits[0]), implot.BoxedValue(limits[1]))
            )
            links[0].value, links[1].value = limits
            # Links seed each new live range without locking native mouse input.
            implot.setup_axis_links(implot.ImAxis_.x1, *links)
        return False

    def _setup_shared_x(self, state, index, cell):
        if not getattr(state, "following_live", False):
            return super()._setup_shared_x(state, index, cell)
        return False

    def _time_series_input(self, state, index, cell, lo, hi):
        if self.workspace is None or not state.is_time_plot(cell):
            return
        if index + 1 in self._requested_resets:
            # Native fitting can change the old window while the second click
            # is held. Preserve the selected time depth until our reset runs.
            return
        hovered = implot.is_plot_hovered() or implot.is_axis_hovered(implot.ImAxis_.x1)
        wheel = imgui.get_io().mouse_wheel if hovered else 0.0
        anchor = self._anchors.get(id(cell), (lo, hi))
        tolerance = max(1e-9, (anchor[1] - anchor[0]) * 1e-6)
        changed = abs(lo - anchor[0]) > tolerance or abs(hi - anchor[1]) > tolerance
        if (
            state.following_live
            and hovered
            and (
                (wheel and imgui.get_io().key_shift)
                or (
                    changed
                    and not wheel
                    and imgui.is_mouse_dragging(implot.get_input_map().pan)
                )
            )
        ):
            self._driver = index
            self.workspace.window_seconds = max(
                0.001, min(self.workspace.maximum_depth(), hi - lo)
            )
            self.workspace.inspect((lo, hi))
        elif hovered and hi > lo and (wheel or not state.following_live):
            self.workspace.window_seconds = max(
                0.001, min(self.workspace.maximum_depth(), hi - lo)
            )
        self._handle_box_zoom(state, index, cell, lo, hi)

    def _handle_box_zoom(self, state, index, cell, lo, hi):
        selecting = implot.is_plot_selected()
        if selecting:
            if self._selection is None:
                button = implot.get_input_map().select
                self._selection = {
                    "cell": id(cell),
                    "button": button,
                    "inspect": imgui.get_io().key_shift,
                    "anchor": (lo, hi),
                    "box": None,
                }
            selection = self._selection
            if selection["cell"] != id(cell):
                return
            box = implot.get_plot_selection()
            selection["box"] = (box.x.min, box.x.max, box.y.min, box.y.max)
            if selection["inspect"] and state.following_live:
                self._driver = index
                self.workspace.inspect((lo, hi))
        selection = self._selection
        if selection is None or selection["cell"] != id(cell):
            return
        if imgui.is_mouse_clicked(implot.get_input_map().select_cancel):
            self._selection = None
        elif imgui.is_mouse_released(selection["button"]):
            self._selection = None
            box = selection["box"]
            if box is None or box[1] <= box[0] or box[3] <= box[2]:
                return
            self._driver = index
            self.workspace.window_seconds = max(
                0.001, min(self.workspace.maximum_depth(), box[1] - box[0])
            )
        elif not selecting and not imgui.is_mouse_down(selection["button"]):
            self._selection = None

    def _maybe_echo_zoom(self, state, index, lo, hi, *, suppress):
        if not getattr(state, "following_live", False):
            super()._maybe_echo_zoom(state, index, lo, hi, suppress=suppress)

    def render(self, state):
        cells = {id(cell) for cell in state.cells}
        self._axis_links = {
            key: value for key, value in self._axis_links.items() if key in cells
        }
        self._anchors = {
            key: value for key, value in self._anchors.items() if key in cells
        }
        if self._selection is not None and self._selection["cell"] not in cells:
            self._selection = None
        super().render(state)

    def _display(self, state, slot, run, channel, lo, hi, budget):
        source = run.data_source()
        offset = run.time_offset
        # Keep the last completed display while the next immutable snapshot is
        # decimated. The key changes with data; identity changes only per run.
        identity = (run.id, channel, offset)
        key = (identity, source.metadata.identity, lo, hi, budget)

        def compute(cancel):
            data = source.read_plot(channel, lo, hi, budget, cancel, offset=offset)
            return shift_time(data.time, offset), data.values, data.raw_count

        return self._request_data(
            state, slot, key, identity, [source], compute, continuous=True
        )


class LiveWorkspace:
    def __init__(self, controller=None, repo=None):
        self.controller = controller or LiveController()
        self.state = AppState()
        self.state.live_workspace = self
        self.state.async_exports = True
        self.state.registry.cache.limit = 64 * 1024**2
        self.plots = LivePlotsPanel(self)
        self.endpoint = "127.0.0.1:19740"
        self.ip = "192.168.1.233"
        self.port = 1000
        self.output = new_output_directory(repo)  # Next local service startup only.
        self.mapping = ""
        self.mapping_is_explicit = False
        self._repository_settings = None
        self.repo = str(repo) if repo is not None else None
        self._user_directory = None
        self._xsct_dialog = None
        self._repo_dialog = None
        self._repo_future = None
        from ..workers import CancellableExecutor

        self._repo_executor = CancellableExecutor(name="repository-setup")
        self.repository_selected = lambda root, directory: None
        self.repo_error = ""
        self.tool_error = ""
        try:
            restore_xsct(repo)
        except (OSError, ValueError, KeyError) as exc:
            self.tool_error = str(exc)
        self.flash_available = xsct_available(self.repo)
        self.follow = True
        self.paused = False
        self.window_seconds = 2.0
        self.query = ""
        self._observable_index = 0
        self.selected_slot = None
        self.variable_query = ""
        self.variable_values = {}
        self.run = None
        self._source = None
        self._epoch = None
        self._revision = -1
        self.update = self.controller.latest()
        self.error = ""
        self.pending_message = ""
        self._pending_completion = 0
        self._last_feedback = None
        self._pending_plot_setup = None
        self._reconnect_signals = {}
        self.settings_notice = ""
        self.available = importlib.util.find_spec("ultrazohm_cli") is not None
        self.scripts = ScriptRunner(send_stop=self.controller.send_stop)
        self.load_live_settings()

    def block_reason(self, action="manual"):
        return action_block_reason(
            action, flashing=self.controller.flashing, script_busy=self.scripts.busy
        )

    @property
    def repository_ready(self):
        return bool(
            self.repo
            and (self.mapping or self._repository_settings)
            and self._repo_future is None
        )

    def prepare_repository(self, path):
        if (
            self._repo_future is not None
            or self.update.attached
            or self.pending_message
            or self.scripts.busy
            or self.controller.flashing
        ):
            return
        self.repo_error = ""

        def prepare(cancel):
            from ..live_mapping import repository
            from ..settings import load_repository_settings

            root = repository(path)
            settings = load_repository_settings(root)
            return root, settings

        self._repo_future = self._repo_executor.submit(prepare)

    def _poll_repository(self):
        if self._repo_dialog is not None and self._repo_dialog.ready():
            selected = self._repo_dialog.result()
            self._repo_dialog = None
            if selected:
                self.prepare_repository(selected)
        if self._repo_future is None or not self._repo_future.done():
            return
        future, self._repo_future = self._repo_future, None
        try:
            root, settings = future.result()
            directory = settings.path.parent
            self.repository_selected(root, directory)
            self.repo, self.mapping = str(root), ""
            self.mapping_is_explicit = False
            self._repository_settings = settings
            self._user_directory = directory
            self.output = new_output_directory(root)
            self.load_live_settings()
            try:
                restore_xsct(root)
                self.flash_available = xsct_available(self.repo)
                self.tool_error = ""
            except (OSError, ValueError, KeyError) as exc:
                self.tool_error = str(exc)
        except Exception as exc:
            self.repo_error = f"Could not prepare ultrazohm_sw root directory: {exc}"

    def load_live_settings(self, *, strict=False):
        from ..live_settings import read_view

        self.settings_notice = ""
        try:
            saved = read_view(self.user_directory() / "live_view.json")
            if saved is None and strict:
                raise FileNotFoundError("No saved live view preferences")
            if saved is not None:
                for key in (
                    "endpoint",
                    "ip",
                    "port",
                    "follow",
                    "window_seconds",
                    "query",
                    "variable_query",
                    "variable_values",
                ):
                    setattr(self, key, saved[key])
                self.paused = False
                self._pending_plot_setup = saved["plots"]
                if saved.get("output_parent"):
                    self.output = new_output_directory(parent=saved["output_parent"])
                self._restore_plot_setup()
        except (OSError, ValueError, KeyError, TypeError) as exc:
            if strict:
                raise
            self.settings_notice = f"Could not load live settings: {exc}"

    def _restore_plot_setup(self):
        if self._pending_plot_setup is None:
            return
        from ..live_settings import restore_plots

        restore_plots(
            self.state,
            self._pending_plot_setup,
            lambda name: (
                (self.run.id, name)
                if self.run is not None and name in self.run.signals
                else None
            ),
        )
        if self.run is not None:
            self._pending_plot_setup = None
            # An inspect preference freezes the first available snapshot, rather
            # than blocking its arrival or silently continuing to refresh it.
            self.paused = not self.follow
            self.state.following_live = self.follow

    def presentation_status(self):
        update = self.controller.latest()
        return {
            "attached": update.attached,
            "endpoint": self.controller.endpoint,
            "follow": self.follow and not self.paused,
            "paused": self.paused,
            "window_seconds": self.window_seconds,
            "maximum_depth": self.maximum_depth(),
            "has_data": self.run is not None,
            "error": update.error or self.error,
        }

    def request_attachment(self, operation, **kwargs):
        if operation not in ("attach", "detach"):
            raise ValueError("Expected attach or detach")
        if operation == "attach" and self._repo_future is not None:
            raise RuntimeError(
                "Wait for ultrazohm_sw root directory preparation to finish."
            )
        if reason := self.block_reason(operation):
            raise RuntimeError(reason)
        return self.controller.request_attachment(operation, **kwargs)

    def save_live_settings(self, *, startup=False):
        from ..live_settings import save_startup_profile, save_view_preferences

        try:
            directory = (
                save_startup_profile(self) if startup else save_view_preferences(self)
            )
            label = "Startup profile" if startup else "View preferences"
            self.settings_notice = f"{label} saved to {directory}"
        except (OSError, ValueError, KeyError, TypeError, RuntimeError) as exc:
            self.settings_notice = f"Could not save live settings: {exc}"

    def send(self, operation, **kwargs):
        try:
            if operation == "attach" and self._repo_future is not None:
                raise RuntimeError(
                    "Wait for ultrazohm_sw root directory preparation to finish."
                )
            if (
                operation == "connect"
                or (operation == "flash" and not self.update.attached)
            ) and not self.repository_ready:
                raise RuntimeError(
                    "Select and prepare the ultrazohm_sw root directory first."
                )
            if reason := self.block_reason(operation):
                raise RuntimeError(reason)
            if operation == "stop":
                self.controller.cancel_pending_commands()
                if not self.scripts.busy:
                    self.scripts.endpoint = self.controller.endpoint
                self.scripts.stop()
                self.error = ""
                return
            if operation in ("connect", "connect_device", "attach"):
                self.pending_message = (
                    "Attaching to service…" if operation == "attach" else "Connecting…"
                )
                self._pending_completion = (
                    self.controller.latest().completed_commands + 1
                )
            if operation in ("attach", "detach"):
                self.request_attachment(operation, **kwargs)
            else:
                self.controller.submit(operation, **kwargs)
            if operation == "shutdown":
                self.output = new_output_directory(
                    parent=Path(self.output).expanduser().resolve().parent
                )
            self.error = ""
        except Exception as exc:
            self.error = str(exc)
            self.pending_message = ""

    def pump(self, main_state=None):
        from ..exports import poll

        poll(self.state)
        self._poll_repository()
        self.scripts.poll()
        update = self.controller.latest()
        self.update = update
        self.flash_available = (
            bool(update.status.get("firmware_available"))
            if update.attached
            else xsct_available(self.repo)
        )
        if self._xsct_dialog is not None and self._xsct_dialog.ready():
            selected = self._xsct_dialog.result()
            self._xsct_dialog = None
            if selected:
                try:
                    select_xsct(selected[0], self.repo)
                    self.flash_available = xsct_available(self.repo)
                    self.tool_error = ""
                except (OSError, ValueError) as exc:
                    self.tool_error = str(exc)
        if main_state is not None:
            for _ in range(200):
                try:
                    level, text = self.controller.messages.get_nowait()
                except Empty:
                    break
                getattr(main_state.console, level)(text)
        if update.revision == self._revision:
            return
        self._revision = update.revision
        if update.completed_commands >= self._pending_completion:
            self.pending_message = ""
        feedback = (update.activity, update.error, update.notice)
        if main_state is not None and feedback != self._last_feedback:
            if update.error:
                main_state.console.error("Live: " + update.error)
            elif update.activity:
                main_state.console.info("Live: " + update.activity)
            elif update.notice:
                main_state.console.ok("Live: " + update.notice)
            self._last_feedback = feedback
        if not self.paused and update.source is None and update.epoch != self._epoch:
            if self.run is not None:
                self._remember_live_signals()
                self.state.remove_run(self.run.id)
            self.run = self._source = None
            self._epoch = update.epoch
        if (
            self.paused
            or update.source is None
            or (update.source is self._source and update.epoch == self._epoch)
        ):
            return
        source = update.source
        if self.run is None or self._epoch is None or self._epoch[0] != update.epoch[0]:
            if self.run is not None:
                self._remember_live_signals()
                self.state.remove_run(self.run.id)
            self.run = self.state.registry.add_source("Live UltraZohm", "", source)
            self.run.reloadable = False
            self._epoch = update.epoch
        else:
            run = self.run
            previous = getattr(self, "_source_assignments", {})
            current = {item["channel"]: item["name"] for item in update.assignments}
            replacements = {
                name: current.get(slot)
                for slot, name in previous.items()
                if name not in source.metadata.channels
            }

            def remap(ref):
                if ref[0] != run.id or ref[1] in source.metadata.channels:
                    return ref
                name = replacements.get(ref[1])
                return (run.id, name) if name in source.metadata.channels else None

            for cell in self.state.cells:
                cell.signals = list(
                    dict.fromkeys(
                        mapped for ref in cell.signals if (mapped := remap(ref))
                    )
                )
                cell.y2_signals = list(
                    dict.fromkeys(
                        mapped for ref in cell.y2_signals if (mapped := remap(ref))
                    )
                )
                if cell.xy_source is not None:
                    cell.xy_source = remap(cell.xy_source)
            run.source = source
            run.time = run.time_raw = SourceColumn(source)
            run.signals = {
                name: Signal(name, "", SourceColumn(source, name), run.id)
                for name in source.metadata.channels
            }
            run.mark_time_changed()
            self._epoch = update.epoch
        self._source_assignments = {
            item["channel"]: item["name"] for item in update.assignments
        }
        self._source = source
        self._restore_plot_setup()
        self._rebind_live_signals()

    def _remember_live_signals(self):
        for cell in self.state.cells:
            if id(cell) in self._reconnect_signals:
                continue
            self._reconnect_signals[id(cell)] = (
                cell,
                [name for _, name in cell.signals],
                [name for _, name in cell.y2_signals],
                cell.xy_source[1] if cell.xy_source else None,
            )

    def _rebind_live_signals(self):
        cells = {id(cell) for cell in self.state.cells}
        catalog = self.update.catalog.get("observables")
        removed = set()
        for key, (cell, signals, secondary, xy) in list(
            self._reconnect_signals.items()
        ):
            if key not in cells:
                del self._reconnect_signals[key]
                continue
            available = self.run.signals
            cell.signals = [
                (self.run.id, name) for name in signals if name in available
            ]
            cell.y2_signals = [
                (self.run.id, name) for name in secondary if name in available
            ]
            cell.xy_source = (self.run.id, xy) if xy in available else None
            names = set(signals) | set(secondary) | ({xy} if xy else set())
            missing = names - set(available)
            absent = missing - set(catalog) if catalog is not None else set()
            removed.update(absent)
            if not (missing - absent):
                del self._reconnect_signals[key]
            else:
                self._reconnect_signals[key] = (
                    cell,
                    [n for n in signals if n not in absent],
                    [n for n in secondary if n not in absent],
                    xy if xy not in absent else None,
                )
        if removed:
            self.controller._message(
                "info",
                "Live observables no longer available: " + ", ".join(sorted(removed)),
            )

    def freeze(self, target):
        """Copy the visible live window to the ordinary offline-analysis registry."""
        if self.run is None:
            return
        lo, hi = self.run.source.metadata.time_range
        if self.state.cells and self.state.cells[0].x_lim is not None:
            lo, hi = self.state.cells[0].x_lim
        t, ys = self.run.read_window(list(self.run.signals), lo, hi)
        if not len(t):
            raise ValueError("The visible live window contains no samples")
        run = target.registry.add_run(
            "Live snapshot " + time.strftime("%H:%M:%S"),
            "",
            t.copy(),
            {n: y.copy() for n, y in ys.items()},
            {},
        )
        run.reloadable = False
        refs = self.state.cells[0].signals or [(self.run.id, n) for n in list(ys)[:1]]
        for _, name in refs:
            if name in run.signals:
                target.cells[0].add((run.id, name))
        target.console.info(
            f"Frozen {len(t):,} live samples for analysis (not saved to disk)"
        )
        return run

    def render_data(self, main_state):
        imgui.begin_disabled(bool(self.block_reason()))
        try:
            self._render_data(main_state)
        finally:
            imgui.end_disabled()
        self._render_flash_confirmation()

    def user_directory(self):
        if self._user_directory is None:
            from ..user_paths import data_directory

            self._user_directory = data_directory(self.repo)
        return self._user_directory

    def _render_data(self, main_state):
        if not self.available:
            imgui.text_wrapped(
                "Live acquisition requires the ultrazohm_cli package, which is available for Windows and Linux x86-64."
            )
            return
        activity = (
            self.update.activity
            or self.pending_message
            or (
                "Preparing ultrazohm_sw root directory…"
                if self._repo_future is not None
                else ""
            )
        )
        error = self.error or self.update.error
        if error and not activity:
            imgui.text_colored((1.0, 0.35, 0.3, 1.0), "Connection / command failed")
            imgui.text_wrapped(error)
        elif activity:
            imgui.text_colored((1.0, 0.8, 0.25, 1.0), activity)
        elif self.update.attached and self.update.status.get("state", {}).get(
            "connected"
        ):
            receiving = (
                self.update.received_at
                and time.monotonic() - self.update.received_at < 1
            )
            imgui.text_colored(
                (0.3, 0.9, 0.5, 1.0) if receiving else (1.0, 0.8, 0.25, 1.0),
                "Connected — receiving live data"
                if receiving
                else "Connected — waiting for live data",
            )
        else:
            imgui.text_disabled("Device disconnected")
        if self.update.attached:
            imgui.text_disabled(f"Attached to service at {self.controller.endpoint}")
        imgui.separator()
        imgui.begin_disabled(self.update.attached)
        _, self.endpoint = imgui.input_text("Service endpoint", self.endpoint)
        imgui.end_disabled()
        _, self.ip = imgui.input_text("Device IP", self.ip)
        _, port = imgui.input_int("Device port", self.port)
        self.port = max(1, min(65535, port))
        imgui.begin_disabled(bool(activity))
        device_connected = self.update.status.get("state", {}).get("connected", False)
        connection_label = "Connect"
        connection_help = "Start a viewer-managed service and connect to the selected UltraZohm IP. For a service already running, use Existing service > Attach."
        if self.update.attached:
            if device_connected:
                connection_label = "Disconnect"
                connection_help = "Send device Stop, finalize recordings, and shut down the service. Keep the viewer open."
            else:
                connection_label = "Connect device"
                connection_help = "Connect the attached service to the selected device IP and port on the service machine."
        imgui.begin_disabled(not self.update.attached and not self.repository_ready)
        if imgui.button(connection_label):
            if self.update.attached and device_connected:
                self.send("shutdown")
            elif self.update.attached:
                self.send(
                    "connect_device",
                    endpoint=self.controller.endpoint,
                    ip=self.ip,
                    port=self.port,
                )
            else:
                self.send(
                    "connect",
                    endpoint=self.endpoint,
                    ip=self.ip,
                    port=self.port,
                    output=self.output,
                    repo=None if self.mapping_is_explicit else self.repo,
                    mapping=self.mapping if self.mapping_is_explicit else "",
                    user_directory=str(self.user_directory()),
                )
        imgui.end_disabled()
        if imgui.is_item_hovered(imgui.HoveredFlags_.allow_when_disabled):
            imgui.set_tooltip(connection_help)

        def next_button(label):
            # Keep the actions together, wrapping in narrow docked panels.
            width = (
                imgui.calc_text_size(label).x + 2 * imgui.get_style().frame_padding.x
            )
            right = imgui.get_cursor_screen_pos().x + imgui.get_content_region_avail().x
            if (
                imgui.get_item_rect_max().x + imgui.get_style().item_spacing.x + width
                <= right
            ):
                imgui.same_line()

        next_button("Flash UZ")
        imgui.begin_disabled(
            not self.flash_available
            or (not self.update.attached and not self.repository_ready)
        )
        if imgui.button("Flash UZ"):
            imgui.open_popup("Flash UltraZohm?")
        imgui.end_disabled()
        if imgui.is_item_hovered(imgui.HoveredFlags_.allow_when_disabled):
            imgui.set_tooltip(
                (
                    "Configure Vitis XSCT on the service machine and restart the service."
                    if self.update.attached
                    else "Select the Vitis XSCT launcher before starting the local service."
                )
                if not self.flash_available
                else "Ask for confirmation, then send device Stop, finalize logging, replace the acquisition session, flash, and reconnect on the service machine."
            )
        imgui.end_disabled()
        imgui.begin_disabled(
            pfd is None
            or self._xsct_dialog is not None
            or bool(activity)
            or self.update.attached
        )
        if imgui.button("Browse for XSCT"):
            self._xsct_dialog = pfd.open_file(
                "Select Vitis XSCT launcher",
                "",
                ["XSCT launcher", "xsct xsct.exe xsct.cmd xsct.bat"],
            )
        imgui.end_disabled()
        next_button("Browse for ultrazohm_sw")
        imgui.begin_disabled(
            pfd is None
            or self._repo_dialog is not None
            or self._repo_future is not None
            or bool(activity)
            or self.update.attached
            or self.scripts.busy
        )
        if imgui.button("Browse for ultrazohm_sw"):
            self._repo_dialog = pfd.select_folder(
                "Select ultrazohm_sw root directory", self.repo or str(Path.cwd())
            )
        imgui.end_disabled()
        next_button("Save view preferences")
        if imgui.button("Save view preferences"):
            self.save_live_settings()
        next_button("Save startup profile")
        imgui.begin_disabled(
            not self.repository_ready or bool(activity) or self.scripts.busy
        )
        if imgui.button("Save startup profile"):
            self.save_live_settings(startup=True)
        imgui.end_disabled()
        if imgui.is_item_hovered(imgui.HoveredFlags_.allow_when_disabled):
            imgui.set_tooltip(
                "Save startup channels for the selected local firmware workspace. No device commands are sent."
            )
        if self.settings_notice:
            imgui.text_wrapped(self.settings_notice)
        if self._repo_future is not None:
            imgui.text_wrapped(
                "Preparing ultrazohm_sw root directory: generating mapping and loading settings…"
            )
        elif self.repository_ready:
            imgui.text_wrapped("ultrazohm_sw root directory: " + self.repo)
        else:
            imgui.text_wrapped(
                "Select the ultrazohm_sw root directory to enable Connect and Flash UZ."
            )
        if self.repo_error:
            imgui.text_wrapped(self.repo_error)
        if self.tool_error:
            imgui.text_wrapped(self.tool_error)
        if imgui.collapsing_header("Existing service"):
            imgui.begin_disabled(bool(activity))
            if imgui.button("Attach"):
                self.send("attach", endpoint=self.endpoint, mapping=self.mapping)
            if imgui.is_item_hovered(imgui.HoveredFlags_.allow_when_disabled):
                imgui.set_tooltip(
                    "Attach to the service at the selected endpoint without starting a service or changing its device connection."
                )
            imgui.same_line()
            imgui.begin_disabled(not self.update.attached)
            if imgui.button("Detach"):
                self.send("detach")
            if imgui.is_item_hovered(imgui.HoveredFlags_.allow_when_disabled):
                imgui.set_tooltip(
                    "Detach only this viewer. Acquisition and logging continue; no device Stop is sent."
                )
            imgui.same_line()
            if imgui.button("Shutdown"):
                self.send("shutdown")
            if imgui.is_item_hovered(imgui.HoveredFlags_.allow_when_disabled):
                imgui.set_tooltip(
                    "Same as Disconnect: send device Stop, finalize recordings, and exit the attached service, including one started externally."
                )
            imgui.end_disabled()
            imgui.end_disabled()
        if imgui.collapsing_header("Service settings (used when launching)"):
            _, self.output = imgui.input_text("New session directory", self.output)
            if self.mapping_is_explicit:
                imgui.text_wrapped("Channel mapping JSON: " + self.mapping)
            else:
                imgui.text_wrapped(
                    "Firmware repository: " + (self.repo or "not selected")
                )
            if self.repository_ready:
                imgui.text_wrapped(
                    "Runtime settings: " + str(self.user_directory() / "settings.json")
                )
            imgui.text_wrapped(
                "Connect launches a new service with these settings. Use Existing service to attach to a running service."
            )
        state = self.update.status.get("state", {})
        profile = self.update.catalog
        imgui.separator()
        if imgui.collapsing_header("Connection details"):
            if self.update.attached and self.update.status.get("output"):
                imgui.text_wrapped(
                    "Service recording directory: " + self.update.status["output"]
                )
            imgui.text_unformatted(
                "Service: " + ("attached" if self.update.attached else "detached")
            )
            imgui.text_unformatted(
                "Device: " + ("connected" if state.get("connected") else "disconnected")
            )
            imgui.text_unformatted(
                "Platform: " + str(state.get("platform_state") or "unavailable")
            )
            if self.update.received_at:
                age = time.monotonic() - self.update.received_at
                imgui.text_unformatted(
                    f"Last data: {age:.1f}s ago" + (" — STALE" if age > 1 else "")
                )
            if self.run:
                imgui.text_unformatted(
                    f"Visible RAM: {self.run.n_rows:,} samples / {self.run.duration:.2f}s"
                )
            if profile:
                imgui.text_wrapped(
                    "Mapping: " + profile.get("channel_mapping_name", "")
                )
            if self.update.notice:
                imgui.text_wrapped(self.update.notice)
        if state.get("error"):
            imgui.text_wrapped("Device error: " + str(state["error"]))
        if self.update.error or self.error:
            imgui.text_wrapped("Error: " + (self.error or self.update.error))
        logging = self.update.status.get("logging", {})
        imgui.separator_text("Logging")
        self._render_logging(main_state, state)
        imgui.separator()
        imgui.text_wrapped(
            "Drag a channel into Live Plots. Double-click to change its observable."
        )
        locked = any(
            v.get("phase") in ("recording", "paused") for v in logging.values()
        )
        if locked:
            imgui.text_disabled("Stop fast and slow logging to change assignments.")
        for assignment in self.update.assignments:
            slot, name = assignment["channel"], assignment["name"]
            imgui.selectable(f"{slot:02d}: {name or 'unassigned'}", False)
            if (
                not locked
                and imgui.is_item_hovered()
                and imgui.is_mouse_double_clicked(0)
            ):
                self.selected_slot, self.query = slot, ""
                imgui.open_popup("Select observable")
            if (
                name
                and self.run
                and name in self.run.signals
                and imgui.begin_drag_drop_source()
            ):
                self.state.dragged_ref = (self.run.id, name)
                imgui.set_drag_drop_payload_py_id(LIVE_SIGNAL_DND_TYPE, 0)
                imgui.text_unformatted(name)
                imgui.end_drag_drop_source()
        self._observable_picker(profile, locked)

    def _observable_picker(self, profile, locked):
        if imgui.begin_popup("Select observable"):
            imgui.text_unformatted(f"Channel {self.selected_slot}")
            appearing = imgui.is_window_appearing()
            if appearing:
                self._observable_index = 0
                imgui.set_keyboard_focus_here()
            step = 0

            def navigate(data):
                nonlocal step
                if data.event_key == imgui.Key.down_arrow:
                    step = 1
                elif data.event_key == imgui.Key.up_arrow:
                    step = -1
                return 0

            previous = self.query
            submitted, self.query = imgui.input_text(
                "Fuzzy search",
                self.query,
                imgui.InputTextFlags_.enter_returns_true
                | imgui.InputTextFlags_.callback_history,
                navigate,
            )
            changed = self.query != previous
            matches = fuzzy_names(profile.get("observables", {}), self.query)
            self._observable_index = (
                0
                if changed
                else max(0, min(len(matches) - 1, self._observable_index + step))
            )
            enabled = not locked and self.update.attached
            escaped = imgui.is_key_pressed(imgui.Key.escape)
            if escaped:
                imgui.close_current_popup()
            elif submitted and enabled and matches:
                self.send(
                    "set_observable",
                    name=matches[self._observable_index],
                    channel=self.selected_slot,
                )
                imgui.close_current_popup()
            elif submitted:
                imgui.set_keyboard_focus_here(-1)
            imgui.text_disabled("Up/Down: choose  |  Enter: select  |  Esc: cancel")
            imgui.begin_disabled(not enabled)
            imgui.begin_child(
                "observable_results", imgui.ImVec2(em_size(32), em_size(16))
            )
            for index, name in enumerate(matches):
                selected = index == self._observable_index
                if (
                    imgui.selectable(name, selected)[0]
                    and not submitted
                    and not escaped
                ):
                    self.send("set_observable", name=name, channel=self.selected_slot)
                    imgui.close_current_popup()
                if selected and (step or changed or appearing):
                    imgui.set_scroll_here_y()
            if not matches:
                imgui.text_disabled("No matching observables")
            imgui.end_child()
            imgui.end_disabled()
            imgui.end_popup()

    def _render_logging(self, main_state, state):
        logging = self.update.status.get("logging", {})
        flags = (
            imgui.TableFlags_.sizing_stretch_same | imgui.TableFlags_.borders_inner_v
        )
        if imgui.begin_table("##logging", 2, flags):
            for stream, title, start, stop in (
                ("fast", "Fast logging", "start_logging", "stop_logging"),
                (
                    "slow",
                    "Slow logging",
                    "start_logging_slow_data",
                    "stop_logging_slow_data",
                ),
            ):
                imgui.table_next_column()
                info = logging.get(stream, {})
                phase = info.get("phase", "idle")
                imgui.text_unformatted(f"{title}: {phase}")
                imgui.begin_disabled(
                    not self.update.attached or not state.get("connected")
                )
                imgui.begin_disabled(phase not in ("idle", "complete", "failed"))
                if imgui.button("Start##" + stream):
                    self.send(start)
                imgui.end_disabled()
                imgui.same_line()
                imgui.begin_disabled(phase not in ("recording", "paused"))
                if imgui.button("Stop logging##" + stream):
                    self.send(stop)
                imgui.end_disabled()
                imgui.end_disabled()
                path = info.get("parquet")
                if path:
                    imgui.text_wrapped(str(path))
                if info.get("error"):
                    imgui.text_wrapped(str(info["error"]))
                if phase == "complete" and path:
                    if imgui.button("Open completed log##" + stream):
                        main_state.request_load(path)
            imgui.end_table()

    def render_control(self):
        state = self.update.status.get("state", {})
        imgui.text_unformatted(
            "Platform: " + str(state.get("platform_state") or "unavailable")
        )
        imgui.begin_disabled(
            not self.scripts.busy
            and (
                not self.update.attached
                or (not state.get("connected") and not self.controller.flashing)
            )
        )
        for label, operation in [
            ("Enable System", "enable_system"),
            ("Enable Control", "enable_control"),
            ("Stop", "stop"),
        ]:
            imgui.begin_disabled(bool(self.block_reason(operation)))
            if imgui.button(label):
                self.send(operation)
            imgui.end_disabled()
            imgui.same_line()
        imgui.new_line()
        imgui.begin_disabled(bool(self.block_reason()))
        # As many buttons as the service's mapping defines (8 in standard firmware).
        user = user_buttons(self.update.catalog)
        button_width = max(
            (imgui.calc_text_size(label).x for _, label in user), default=0.0
        ) + em_size(2.0)
        feedback_available = (
            self.update.attached
            and state.get("connected")
            and state.get("frames", 0) > 0
            and not self.update.error
        )
        for number, label in user:
            if imgui.button(
                f"{label}###user_button_{number}", imgui.ImVec2(button_width, 0.0)
            ):
                self.send("button", number=number)
            if number > FEEDBACK_BUTTONS:
                # The status word has no bit for this button: no on/off state.
                continue
            imgui.same_line()
            buttons = state.get("user_buttons", ())
            known = len(buttons) == FEEDBACK_BUTTONS
            active = buttons[number - 1] if known else False
            if not feedback_available or not known:
                imgui.text_disabled("?")
            elif active:
                imgui.text_colored((0.3, 0.9, 0.5, 1.0), "ACT")
            else:
                imgui.text_disabled("—")
            if imgui.is_item_hovered(imgui.HoveredFlags_.allow_when_disabled):
                feedback = (
                    ("Active" if active else "Inactive")
                    if feedback_available
                    else "Unavailable"
                )
                imgui.set_tooltip(
                    f"Device feedback: status bit {number + 3}. {feedback}"
                )
        imgui.separator()
        self._render_variables()
        imgui.end_disabled()
        imgui.end_disabled()
        if self.update.error or self.error:
            imgui.text_wrapped("Error: " + (self.error or self.update.error))

    def _render_variables(self):
        _, self.variable_query = imgui.input_text(
            "Filter variables", self.variable_query
        )
        variables = self.update.catalog.get("variables", {})
        names = sorted(variables, key=lambda name: (variables[name], name))
        if self.variable_query.strip():
            matches = set(fuzzy_names(names, self.variable_query))
            names = [name for name in names if name in matches]
        flags = (
            imgui.TableFlags_.row_bg
            | imgui.TableFlags_.borders_inner_v
            | imgui.TableFlags_.resizable
            | imgui.TableFlags_.scroll_y
        )
        available = imgui.get_content_region_avail()
        error = self.error or self.update.error
        footer_height = 0.0
        if error:
            footer_height = (
                imgui.calc_text_size(
                    "Error: " + error, wrap_width=max(em_size(1), available.x)
                ).y
                + imgui.get_style().item_spacing.y
            )
        height = max(imgui.get_frame_height(), available.y - footer_height)
        if imgui.begin_table("##variables", 2, flags, imgui.ImVec2(0.0, height)):
            imgui.table_setup_column("Variable")
            imgui.table_setup_column("Value (Enter to send)")
            imgui.table_setup_scroll_freeze(0, 1)
            imgui.table_headers_row()
            for name in names:
                imgui.table_next_row()
                imgui.table_set_column_index(0)
                imgui.text_unformatted(name)
                imgui.table_set_column_index(1)
                imgui.set_next_item_width(-1.0)
                text = self.variable_values.get(name, "0")
                sent = self.update.variable_sends.get(name)
                try:
                    highlight = (
                        sent is not None
                        and time.monotonic() - sent[0] < 0.2
                        and float(text) == sent[1]
                    )
                except ValueError:
                    highlight = False
                if highlight:
                    for color in (
                        imgui.Col_.frame_bg,
                        imgui.Col_.frame_bg_hovered,
                        imgui.Col_.frame_bg_active,
                    ):
                        imgui.push_style_color(color, (0.12, 0.32, 0.65, 1.0))
                try:
                    submitted, text = imgui.input_text(
                        f"##variable_value_{name}",
                        text,
                        imgui.InputTextFlags_.enter_returns_true,
                    )
                finally:
                    if highlight:
                        imgui.pop_style_color(3)
                self.variable_values[name] = text
                if submitted:
                    try:
                        value = float(text)
                        if not math.isfinite(value):
                            raise ValueError("enter a finite number")
                    except ValueError as exc:
                        self.error = f"Invalid value for {name}: {exc}"
                    else:
                        self.send("set_variable", name=name, value=value)
            imgui.end_table()

    def _start_script(self, path, endpoint, *, viewer_endpoint=None, **run_options):
        if reason := self.block_reason("script"):
            raise RuntimeError(reason)
        if (
            endpoint != self.controller.endpoint
            or not self.update.attached
            or not self.update.status.get("state", {}).get("connected")
        ):
            raise RuntimeError(
                "Service connection changed; connect and press Run again"
            )
        self.controller.cancel_pending_commands()
        if not self.controller.commands_idle():
            raise RuntimeError(
                "A device command is still running; wait for it to finish and press Run again"
            )
        self.scripts.start(
            path, endpoint, viewer_endpoint=viewer_endpoint, **run_options
        )

    def _render_flash_confirmation(self):
        # Wrapped text cannot determine an auto-sized window's width.
        viewport = imgui.get_main_viewport()
        width = min(36 * imgui.get_font_size(), max(1, viewport.work_size.x - 32))
        imgui.set_next_window_size(imgui.ImVec2(width, 0))
        imgui.set_next_window_pos(
            viewport.get_center(), imgui.Cond_.appearing, imgui.ImVec2(0.5, 0.5)
        )
        opened, _ = imgui.begin_popup_modal(
            "Flash UltraZohm?", flags=imgui.WindowFlags_.always_auto_resize
        )
        if not opened:
            return
        imgui.text_wrapped(
            "Send device Stop, finish fast and slow logging, flash the system, and reconnect?"
        )
        imgui.text_wrapped(
            "The service stays running and replaces its acquisition session with a fresh channel mapping."
        )
        if imgui.button("OK"):
            if not self.flash_available:
                self.error = "The selected service has no firmware tooling available"
            else:
                endpoint = (
                    self.controller.endpoint if self.update.attached else self.endpoint
                )
                self.send(
                    "flash",
                    endpoint=endpoint or self.endpoint,
                    ip=self.ip,
                    port=self.port,
                    output=self.output,
                    repo=self.repo,
                )
            imgui.close_current_popup()
        imgui.same_line()
        if imgui.button("Cancel"):
            imgui.close_current_popup()
        imgui.end_popup()

    def maximum_depth(self):
        capacity = self.update.status.get("data_options", {}).get(
            "buffer_samples", 300_000
        )
        period = self.update.catalog.get("sample_period_us", 100.0)
        return max(0.001, capacity * period * 1e-6)

    def inspect(self, limits=None):
        """Freeze the current bounded snapshot; acquisition continues independently."""
        self.follow, self.paused = False, True
        self.state.following_live = False
        for cell in self.state.cells:
            cell.pending_x_lim = None
        if limits is not None:
            self.state.shared_x = limits

    def resume_live(self):
        self.follow, self.paused = True, False
        self._revision = -1
        self.pump()
        self._follow_live_limits()

    def set_follow(self, enabled):
        from ..validation import boolean

        self.resume_live() if boolean(enabled) else self.inspect()

    def set_time_depth(self, seconds):
        from ..validation import finite_float

        seconds = finite_float(seconds)
        if not 0.001 <= seconds <= self.maximum_depth():
            raise ValueError(
                "Time depth must be between 0.001 seconds and the live buffer capacity"
            )
        self.window_seconds = seconds
        if not self.follow or self.paused:
            for cell in self.state.cells:
                if self.state.is_time_plot(cell) and cell.x_lim is not None:
                    center = sum(cell.x_lim) / 2
                    cell.pending_x_lim = (center - seconds / 2, center + seconds / 2)
            self.state.shared_x = None
        self._follow_live_limits()

    def _follow_live_limits(self):
        self.state.following_live = self.follow and not self.paused
        if self.run is not None and self.state.following_live:
            start, stop = self.run.source.metadata.time_range
            limits = (
                max(start, stop - self.window_seconds),
                max(start + 0.000001, stop),
            )
            self.state.shared_x = limits
            for cell in self.state.cells:
                if self.state.is_time_plot(cell):
                    cell.pending_x_lim = limits

    def render_plots(self, main_state):
        changed, follow = imgui.checkbox("Follow live", self.follow and not self.paused)
        if changed:
            self.set_follow(follow)
        imgui.same_line()
        imgui.begin_disabled(self.run is None)
        if imgui.button("Freeze plot 1 for analysis"):
            try:
                self.freeze(main_state)
            except Exception as exc:
                self.error = str(exc)
        imgui.end_disabled()
        imgui.same_line()
        maximum = self.maximum_depth()
        imgui.set_next_item_width(em_size(11.25))
        changed, seconds = imgui.slider_float(
            "Time depth (s)",
            min(self.window_seconds, maximum),
            0.001,
            maximum,
            "%.3f s",
        )
        seconds = max(0.001, min(maximum, seconds))
        if changed or seconds != self.window_seconds:
            self.set_time_depth(seconds)
        if not self.follow or self.paused:
            imgui.text_disabled("Inspect — snapshot frozen; acquisition continues")
        imgui.text_disabled(
            "Zoom: follow  |  Pan / Shift+zoom: inspect  |  Double-click: reset + follow"
        )
        self._follow_live_limits()
        if not self.run:
            imgui.text_wrapped(
                "Connect, then drag channels from Live Data into these plots. History is bounded by the CLI RAM buffer; disk/cloud history is a later step."
            )
        self.plots.render(self.state)

    def close(self):
        if self._repo_dialog is not None:
            self._repo_dialog.kill()
            self._repo_dialog = None
        self._repo_executor.shutdown()
        self.controller.cancel_pending_commands()
        if self._xsct_dialog is not None:
            self._xsct_dialog.kill()
            self._xsct_dialog = None
        self.scripts.close()
        self.controller.close()
        self.state.shutdown()
