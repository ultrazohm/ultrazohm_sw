"""Send fields and user buttons of the checkout's header, checked on the device wire.

The firmware command enum defines how many send fields and buttons exist. A small
JavaScope peer records the commands the service writes, so these tests hold for
the standard 20/8 layout and for headers that append further fields and buttons.
"""

import importlib.util
import json
import os
import select
import socket
import struct
import subprocess
import tempfile
import threading
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BIN = Path(
    os.environ.get(
        "UZ_CLI_BIN",
        ROOT
        / "ultrazohm_cli/target/debug"
        / ("ultrazohm-cli.exe" if os.name == "nt" else "ultrazohm-cli"),
    )
)
# Status bits 4..11 report buttons 1..8; set the first and the last of them.
STATUS = (1 << 4) | (1 << 11)


class RecordingDevice:
    """Stream valid frames of the mapping's geometry and record received commands."""

    def __init__(self, channels, samples):
        self.frame = struct.pack("<I", STATUS) + bytes((channels + 2) * samples * 4)
        self.listener = socket.create_server(("127.0.0.1", 0))
        self.listener.settimeout(0.1)
        self.port = self.listener.getsockname()[1]
        self.commands = []
        self.closed = threading.Event()
        self.thread = threading.Thread(target=self.run, daemon=True)
        self.thread.start()

    def run(self):
        while not self.closed.is_set():
            try:
                connection, _ = self.listener.accept()
            except TimeoutError:
                continue
            with connection:
                try:
                    self.serve(connection)
                except OSError:
                    pass  # The service closed its side.

    def serve(self, connection):
        pending = b""
        while not self.closed.is_set():
            readable, _, _ = select.select([connection], [], [], 0.01)
            if readable:
                data = connection.recv(4096)
                if not data:
                    return
                pending += data
                complete = len(pending) // 8 * 8
                self.commands += struct.iter_unpack("<If", pending[:complete])
                pending = pending[complete:]
            connection.sendall(self.frame)

    def close(self):
        self.closed.set()
        self.thread.join(timeout=5)
        self.listener.close()


@unittest.skipUnless(BIN.exists(), "build Rust CLI first")
class SendFieldAndButtonWireTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        directory = Path(self.tmp.name)
        result = self.run_cli("channel-mapping", "--repo", ROOT)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.mapping = json.loads(result.stdout)
        self.commands = self.mapping["commands"]
        self.fields = self.mapping["javascope"]["send_fields"]
        self.buttons = self.mapping["javascope"]["buttons"]
        mapping = directory / "mapping.json"
        mapping.write_text(result.stdout)
        # No initial observables: the device then receives only what a test sends.
        profile = directory / "profile.json"
        profile.write_text(
            json.dumps(
                {
                    "schema_version": 1,
                    "name": "wire-test",
                    "sample_period_us": 100.0,
                    "initial_channels": {},
                }
            )
        )
        self.device = RecordingDevice(
            self.mapping["channels"], self.mapping["samples_per_packet"]
        )
        self.addCleanup(self.device.close)
        with socket.socket() as reserved:
            reserved.bind(("127.0.0.1", 0))
            self.endpoint = f"127.0.0.1:{reserved.getsockname()[1]}"
        self.log = (directory / "service.log").open("w+")
        self.addCleanup(self.log.close)
        self.service = subprocess.Popen(
            [
                str(BIN),
                "--endpoint",
                self.endpoint,
                "serve",
                "--device",
                f"127.0.0.1:{self.device.port}",
                "--channel-mapping",
                str(mapping),
                "--profile",
                str(profile),
                "--output",
                str(directory / "run"),
            ],
            cwd=directory,
            stdin=subprocess.DEVNULL,
            stdout=self.log,
            stderr=subprocess.STDOUT,
        )
        self.addCleanup(self.stop_service)
        self.wait_for(lambda: self.status()["frames"] > 0)

    def stop_service(self):
        if self.service.poll() is None:
            self.run_cli("--endpoint", self.endpoint, "shutdown")
            try:
                self.service.wait(timeout=20)
            except subprocess.TimeoutExpired:
                self.service.kill()
                self.service.wait()

    def service_output(self):
        self.log.flush()
        self.log.seek(0)
        return self.log.read()

    def wait_for(self, condition, seconds=15):
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            try:
                if result := condition():
                    return result
            except (OSError, RuntimeError, ValueError):
                pass
            self.assertIsNone(self.service.poll(), self.service_output())
            time.sleep(0.03)
        self.fail("timed out waiting for the service: " + self.service_output())

    def run_cli(self, *args):
        return subprocess.run(
            [str(BIN), *map(str, args)],
            cwd=self.tmp.name,
            capture_output=True,
            text=True,
            timeout=15,
        )

    def cli(self, *args):
        result = self.run_cli("--endpoint", self.endpoint, *args)
        if result.returncode:
            raise RuntimeError(result.stderr)
        return json.loads(result.stdout)

    def status(self):
        return self.cli("status")["state"]

    def received(self, count):
        """The first `count` commands the device received, once they have arrived."""
        self.wait_for(lambda: len(self.device.commands) >= count)
        return self.device.commands[:count]

    def test_layout_follows_the_command_enum(self):
        for prefix, entries in (
            ("Set_Send_Field_", self.fields),
            ("My_Button_", self.buttons),
        ):
            numbered = [name for name in self.commands if name.startswith(prefix)]
            self.assertEqual(
                [entry["command"] for entry in entries],
                [f"{prefix}{slot}" for slot in range(1, len(numbered) + 1)],
            )
        catalog = self.cli("catalog")["profile"]
        self.assertEqual(catalog["javascope"], self.mapping["javascope"])
        self.assertEqual(catalog["variables"], self.mapping["variables"])

    def test_cli_presses_every_button_and_reports_feedback_for_the_first_eight(self):
        for button in self.buttons:
            reply = self.cli("button", button["slot"])
            self.assertEqual(reply["outcome"], "sent_unconfirmed")
        expected = [(self.commands[button["command"]], 0.0) for button in self.buttons]
        self.assertEqual(self.received(len(expected)), expected)
        for number in (0, len(self.buttons) + 1):
            result = self.run_cli("--endpoint", self.endpoint, "button", number)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn(f"button must be 1..{len(self.buttons)}", result.stderr)
        state = self.status()
        # The status word has feedback bits for buttons 1..8 only.
        self.assertEqual(state["user_buttons"], [True] + [False] * 6 + [True])
        self.assertEqual(state["status"], STATUS)
        if self.mapping["legacy_javascope_header"]:
            self.assertIsNone(state["platform_state"])
        self.assertEqual(state["commands_sent"], len(expected))
        self.assertEqual(len(self.device.commands), len(expected))

    def test_cli_sets_every_send_field_by_label(self):
        expected = []
        for field in self.fields:
            value = field["slot"] + 0.5
            reply = self.cli("set-variable", field["label"], value)
            self.assertEqual(reply["outcome"], "sent_unconfirmed")
            expected.append((self.commands[field["command"]], value))
        self.assertEqual(self.received(len(expected)), expected)
        result = self.run_cli(
            "--endpoint", self.endpoint, "set-variable", "not_a_send_field", "1"
        )
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("unknown writable variable: not_a_send_field", result.stderr)
        self.assertEqual(len(self.device.commands), len(expected))

    @unittest.skipUnless(
        importlib.util.find_spec("ultrazohm_cli"),
        "install native wheel for Python API tests",
    )
    def test_python_client_addresses_every_button_and_send_field(self):
        from ultrazohm_cli import Client

        client = Client(self.endpoint)
        self.addCleanup(client.close)
        expected = []
        for field in reversed(self.fields):
            value = -float(field["slot"])
            reply = client.set_variable(field["label"], value)
            self.assertEqual(reply["outcome"], "sent_unconfirmed")
            expected.append((self.commands[field["command"]], value))
        for button in reversed(self.buttons):
            client.button(button["slot"])
            expected.append((self.commands[button["command"]], 0.0))
        self.assertEqual(self.received(len(expected)), expected)
        with self.assertRaisesRegex(
            RuntimeError, f"button must be 1..{len(self.buttons)}"
        ):
            client.button(len(self.buttons) + 1)
        with self.assertRaisesRegex(RuntimeError, "unknown writable variable"):
            client.set_variable("not_a_send_field", 1.0)
        state = client.status()["state"]
        self.assertEqual(state["user_buttons"], [True] + [False] * 6 + [True])
        self.assertEqual(len(self.device.commands), len(expected))
        # Shutdown sends device Stop after everything above.
        client.shutdown()
        self.service.wait(timeout=20)
        self.assertEqual(self.device.commands[-1], (self.commands["Stop"], 0.0))


if __name__ == "__main__":
    unittest.main()
