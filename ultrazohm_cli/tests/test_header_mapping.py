"""Generate real mapping JSON from repository-shaped header fixtures."""

import json
import os
import shutil
import socket
import subprocess
import tempfile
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
# Standard header with 20 send fields and 8 buttons. Tests that edit named entries
# use it, so they do not depend on the checkout's application-specific javascope.h.
CLASSIC_HEADER = Path(__file__).resolve().parent / "fixtures/javascope_classic.h"
HEADERS = [
    "vitis/software/Baremetal/src/include/javascope.h",
    "vitis/software/Baremetal/src/include/javascope_status.h",
    "vitis/software/shared/APU_RPU_shared.h",
    "vitis/software/FreeRTOS/main.h",
    "vitis/software/FreeRTOS/defines.h",
]


@unittest.skipUnless(BIN.exists(), "build Rust CLI first")
class HeaderMappingTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        with socket.socket() as listener:
            listener.bind(("127.0.0.1", 0))
            self.endpoint = f"127.0.0.1:{listener.getsockname()[1]}"
        self.repo = Path(self.tmp.name) / "repo with spaces"
        for name in HEADERS:
            target = self.repo / name
            target.parent.mkdir(parents=True, exist_ok=True)
            if name == HEADERS[1]:
                target.write_text(
                    "#define JAVASCOPE_PLATFORM_STATE_MASK UINT32_C(0xC0000000)\n"
                    "#define JAVASCOPE_PLATFORM_IDLE 0\n"
                    "#define JAVASCOPE_PLATFORM_RUNNING UINT32_C(0x40000000)\n"
                    "#define JAVASCOPE_PLATFORM_CONTROL UINT32_C(0x80000000)\n"
                    "#define JAVASCOPE_PLATFORM_ERROR UINT32_C(0xC0000000)\n"
                )
            elif name == HEADERS[0]:
                shutil.copyfile(CLASSIC_HEADER, target)
            else:
                shutil.copyfile(ROOT / name, target)
        self.output = self.repo / "artifacts/channel_mappings/javascope.json"

    def run_cli(self, *args, cwd=None, input=None, env=None):
        return subprocess.run(
            [str(BIN), *map(str, args)],
            check=False,
            cwd=cwd or self.repo,
            input=input,
            env=env,
            capture_output=True,
            text=True,
            timeout=15,
        )

    def test_repository_service_filters_defaults_and_exposes_effective_catalog(self):
        header = self.repo / HEADERS[0]
        header.write_text(
            header.read_text().replace("JSO_theta_mech", "JSO_custom_theta")
        )
        result = self.run_cli("profile", "--repo", self.repo, cwd=self.tmp.name)
        self.assertEqual(result.returncode, 0, result.stderr)
        profile = json.loads(result.stdout)
        self.assertNotIn("4", profile["initial_channels"])
        self.assertIn("3", profile["initial_channels"])
        result = self.run_cli(
            "--endpoint",
            self.endpoint,
            "serve",
            "--interactive",
            "--repo",
            self.repo,
            cwd=self.tmp.name,
            input="catalog\nshutdown\n",
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("JSO_custom_theta", result.stdout)
        self.assertNotIn("JSO_theta_mech", result.stdout)
        output_line = next(
            line
            for line in result.stderr.splitlines()
            if line.startswith("Session output: ")
        )
        session_path = output_line.removeprefix("Session output: ").removesuffix(
            " (logging starts on request)"
        )
        self.assertEqual(
            Path(session_path).parent, self.repo / "artifacts" / "live_logs"
        )
        self.assertFalse(self.output.exists())  # No intermediate mapping file needed.
        self.assertEqual(
            (self.repo / "artifacts/.gitignore").read_text(), "*\n!*/\n!*.json\n"
        )
        # An explicit profile is never silently filtered.
        profile["initial_channels"]["4"] = "JSO_theta_mech"
        path = self.repo / "explicit.json"
        path.write_text(json.dumps(profile))
        result = self.run_cli(
            "--endpoint",
            self.endpoint,
            "serve",
            "--repo",
            self.repo,
            "--profile",
            path,
            cwd=self.tmp.name,
        )
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("invalid initial channel 4", result.stderr)

    def test_repository_selection_is_unambiguous_and_reads_fresh_headers(self):
        result = self.run_cli("channel-mapping", "--repo", self.repo, cwd=self.tmp.name)
        self.assertEqual(result.returncode, 0, result.stderr)
        header = self.repo / HEADERS[0]
        header.write_text(header.read_text().replace("JSO_theta_mech", "JSO_changed"))
        result = self.run_cli("channel-mapping", "--repo", self.repo, cwd=self.tmp.name)
        self.assertIn("JSO_changed", json.loads(result.stdout)["observables"])
        for command in ("serve", "profile"):
            result = self.run_cli(
                command, "--repo", self.repo, "--channel-mapping", "other.json"
            )
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("cannot be used with", result.stderr)

    def test_default_paths_and_mapping_equivalence_without_tools(self):
        result = self.run_cli(
            "create-json-from-javascope-h",
            cwd=self.repo / "vitis/software",
            env={**os.environ, "PATH": ""},
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        generated = json.loads(self.output.read_text())
        self.assertEqual(
            (self.repo / "artifacts/.gitignore").read_text(), "*\n!*/\n!*.json\n"
        )
        result = self.run_cli("channel-mapping", env={**os.environ, "PATH": ""})
        self.assertEqual(result.returncode, 0, result.stderr)
        default = json.loads(result.stdout)
        for field in (
            "api_version",
            "channels",
            "samples_per_packet",
            "observables",
            "slow_signals",
            "variables",
            "commands",
            "platform_state",
        ):
            self.assertEqual(generated[field], default[field], field)
        self.assertEqual(generated["repository"]["commit"], "unknown")

    def test_custom_headers_and_load_generated_mapping(self):
        header = self.repo / HEADERS[0]
        text = header.read_text().replace(
            "\tJSO_ENDMARKER",
            "\tJSO_custom = 100U, // new signal\n\tJSO_next,\n\tJSO_ENDMARKER",
        )
        text = text.replace("\tsend_field_1,", "\t speed_reference, /* new label */")
        text = text.replace("\tMyButton1,", "\tCalibrate motor, // caption")
        text = text.replace("\treceive_field_1,", "\tElapsed time,")
        text = text.replace("\tRPM,", "\tseconds,")
        header.write_text(text)
        geometry = self.repo / HEADERS[4]
        geometry.write_text(
            geometry.read_text().replace(
                "JS_SAMPLES_PER_PACKET 15", "JS_SAMPLES_PER_PACKET 7"
            )
        )
        status = self.repo / HEADERS[1]
        text = status.read_text().replace(
            "JAVASCOPE_PLATFORM_RUNNING", "JAVASCOPE_PLATFORM_ENABLED"
        )
        status.write_text(text)
        destination = self.repo / "custom mapping.json"
        result = self.run_cli(
            "create-json-from-javascope-h",
            "--repo",
            self.repo,
            "--output",
            destination,
            cwd=self.tmp.name,
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        mapping = json.loads(destination.read_text())
        self.assertEqual(mapping["observables"]["JSO_custom"], 100)
        self.assertEqual(mapping["observables"]["JSO_next"], 101)
        self.assertEqual(mapping["variables"]["speed_reference"], 4)
        metadata = mapping["javascope"]
        self.assertEqual(
            metadata["send_fields"][0],
            {
                "slot": 1,
                "command": "Set_Send_Field_1",
                "label": "speed_reference",
                "unit": "seconds",
            },
        )
        self.assertEqual(
            metadata["buttons"][0],
            {"slot": 1, "command": "My_Button_1", "label": "Calibratemotor"},
        )
        self.assertEqual(
            metadata["receive_fields"][0],
            {
                "slot": 1,
                "label": "Elapsedtime",
                "unit": "seconds",
                "signal": "JSSD_FLOAT_SecondsSinceSystemStart",
            },
        )
        self.assertEqual(
            metadata["slow_signal_types"]["JSSD_FLOAT_Error_Code"], "float32"
        )
        self.assertEqual(metadata["slow_signal_types"]["JSSD_ZEROVALUE"], "uint32")
        self.assertEqual(mapping["samples_per_packet"], 7)
        self.assertEqual(mapping["platform_state"]["values"]["1"], "enabled")
        # Default loading regenerates from this checkout, including local edits.
        result = self.run_cli("channel-mapping")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(json.loads(result.stdout), mapping)
        # The output is directly consumable by the CLI, without editing its schema.
        result = self.run_cli(
            "--endpoint",
            self.endpoint,
            "serve",
            "--interactive",
            "--channel-mapping",
            destination,
            "--output",
            self.repo / "session",
            input="status\nshutdown\n",
        )
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_old_mapping_without_presentation_metadata_still_loads(self):
        result = self.run_cli("create-json-from-javascope-h")
        self.assertEqual(result.returncode, 0, result.stderr)
        mapping = json.loads(self.output.read_text())
        mapping.pop("javascope")
        self.output.write_text(json.dumps(mapping))
        result = self.run_cli(
            "--endpoint",
            self.endpoint,
            "serve",
            "--interactive",
            "--channel-mapping",
            self.output,
            "--output",
            self.repo / "session",
            input="status\nshutdown\n",
        )
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_missing_checkout_has_no_bundled_fallback(self):
        result = self.run_cli("channel-mapping", cwd=self.tmp.name)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("generating firmware mapping requires a checkout", result.stderr)

    def test_bad_headers_do_not_replace_output(self):
        self.output.parent.mkdir(parents=True)
        self.output.write_text("keep existing")
        header = self.repo / HEADERS[0]
        original = header.read_text()
        for text in (
            original.replace("JSO_ISR_ExecTime_us,", "JSO_ISR_ExecTime_us = (1 << 2),"),
            original.replace("JSO_ENDMARKER", "JSO_MISSING_END"),
            original.replace("send_field_2,", "send_field_1,"),
            original.replace("JSSD_FLOAT_ZEROVALUE,", "JSSD_FLOAT_unknown,"),
            original.replace("MyButton8,", ""),
            original + "\nJSO_ZEROVALUE=0,\nJSO_ENDMARKER\n",
        ):
            with self.subTest(text=text[-50:]):
                header.write_text(text)
                result = self.run_cli("create-json-from-javascope-h")
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(self.output.read_text(), "keep existing")
        header.write_text(original)
        (self.repo / HEADERS[1]).write_text("// malformed existing header")
        result = self.run_cli("create-json-from-javascope-h")
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(self.output.read_text(), "keep existing")

    def extend_header(self, send_fields=1, buttons=1, labels=True):
        """Append send fields and buttons after Error_Reset, as firmware does to
        keep the IDs of the standard 20 send fields and 8 buttons unchanged."""
        header = self.repo / HEADERS[0]
        text = header.read_text()
        commands = [f"Set_Send_Field_{20 + n}" for n in range(1, send_fields + 1)]
        commands += [f"My_Button_{8 + n}" for n in range(1, buttons + 1)]
        text = text.replace(
            "\tError_Reset,\n",
            "\tError_Reset,\n" + "".join(f"\t{name},\n" for name in commands),
        )
        if labels:
            for marker, entries in (
                ("SND_FLD", [f"extra-field-{n}" for n in range(1, send_fields + 1)]),
                ("SND_LABELS", ["V"] * send_fields),
                (
                    "MYBUTTONS_LABELS",
                    [f"ExtraButton{n}" for n in range(1, buttons + 1)],
                ),
            ):
                end = f"\t{marker}_ENDMARKER"
                self.assertEqual(text.count(end), 1)
                text = text.replace(
                    end, "".join(f"\t{entry},\n" for entry in entries) + end
                )
        header.write_text(text)

    def test_send_fields_and_buttons_follow_the_command_enum(self):
        result = self.run_cli("channel-mapping")
        self.assertEqual(result.returncode, 0, result.stderr)
        classic = json.loads(result.stdout)
        self.assertEqual(len(classic["javascope"]["send_fields"]), 20)
        self.assertEqual(len(classic["javascope"]["buttons"]), 8)
        self.assertEqual(len(classic["variables"]), 20)

        self.extend_header(send_fields=2, buttons=3)
        result = self.run_cli("create-json-from-javascope-h")
        self.assertEqual(result.returncode, 0, result.stderr)
        mapping = json.loads(self.output.read_text())
        # Appended entries follow Error_Reset (32); the standard IDs do not move.
        for name, value in classic["commands"].items():
            self.assertEqual(mapping["commands"][name], value, name)
        self.assertEqual(
            {
                name: value
                for name, value in mapping["commands"].items()
                if name not in classic["commands"]
            },
            {
                "Set_Send_Field_21": 33,
                "Set_Send_Field_22": 34,
                "My_Button_9": 35,
                "My_Button_10": 36,
                "My_Button_11": 37,
            },
        )
        metadata = mapping["javascope"]
        self.assertEqual(
            metadata["send_fields"][20:],
            [
                {
                    "slot": 21,
                    "command": "Set_Send_Field_21",
                    "label": "extra-field-1",
                    "unit": "V",
                },
                {
                    "slot": 22,
                    "command": "Set_Send_Field_22",
                    "label": "extra-field-2",
                    "unit": "V",
                },
            ],
        )
        self.assertEqual(
            metadata["send_fields"][:20], classic["javascope"]["send_fields"]
        )
        self.assertEqual(
            metadata["buttons"][8:],
            [
                {"slot": 9, "command": "My_Button_9", "label": "ExtraButton1"},
                {"slot": 10, "command": "My_Button_10", "label": "ExtraButton2"},
                {"slot": 11, "command": "My_Button_11", "label": "ExtraButton3"},
            ],
        )
        self.assertEqual(len(metadata["receive_fields"]), 20)
        self.assertEqual(mapping["variables"]["extra-field-2"], 34)
        self.assertEqual(mapping["variables"]["send_field_20"], 23)
        # The service accepts exactly the buttons and variables of this mapping.
        result = self.run_cli(
            "--endpoint",
            self.endpoint,
            "serve",
            "--interactive",
            "--channel-mapping",
            self.output,
            "--output",
            self.repo / "session",
            input="button 11\nbutton 12\nbutton 0\n"
            "set-variable extra-field-2 1.5\nset-variable extra-field-3 1.5\n"
            "shutdown\n",
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        errors = [
            line.removeprefix("Error: ")
            for line in result.stderr.splitlines()
            if line.startswith("Error: ")
        ]
        self.assertEqual(
            errors,
            [
                "not connected; use connect first",
                "button must be 1..11",
                "button must be 1..11",
                "not connected; use connect first",
                "unknown writable variable: extra-field-3",
            ],
        )

    def test_display_sections_must_match_the_command_enum(self):
        self.output.parent.mkdir(parents=True)
        self.output.write_text("keep existing")
        header = self.repo / HEADERS[0]
        original = header.read_text()
        self.extend_header(labels=False)
        extended = header.read_text()
        for text, expected in (
            (extended, "21 labels (one per Set_Send_Field_N command), found 20"),
            (
                extended.replace("\tSet_Send_Field_21,\n", ""),
                "MYBUTTONS_LABELS expected 9..=9",
            ),
            (
                original.replace("\tSet_Send_Field_7,\n", ""),
                "Set_Send_Field_7 is missing",
            ),
            (original.replace("\tMy_Button_3,\n", ""), "My_Button_3 is missing"),
            (
                original.replace("\tSet_Send_Field_20,\n", ""),
                "19 labels (one per Set_Send_Field_N command), found 20",
            ),
            (
                original.replace("\tMy_Button_8,\n", ""),
                "MYBUTTONS_LABELS expected 7..=7",
            ),
        ):
            with self.subTest(expected=expected):
                header.write_text(text)
                result = self.run_cli("create-json-from-javascope-h")
                self.assertNotEqual(result.returncode, 0)
                self.assertIn(expected, result.stderr)
                self.assertEqual(self.output.read_text(), "keep existing")

    def test_checkout_header_matches_its_command_enum(self):
        """The checkout's own header, whatever its number of fields and buttons."""
        result = self.run_cli("channel-mapping", "--repo", ROOT, cwd=self.tmp.name)
        self.assertEqual(result.returncode, 0, result.stderr)
        mapping = json.loads(result.stdout)
        metadata = mapping["javascope"]
        for prefix, entries in (
            ("Set_Send_Field_", metadata["send_fields"]),
            ("My_Button_", metadata["buttons"]),
        ):
            numbered = [name for name in mapping["commands"] if name.startswith(prefix)]
            self.assertGreaterEqual(len(numbered), 1)
            self.assertEqual(
                [entry["command"] for entry in entries],
                [f"{prefix}{slot}" for slot in range(1, len(numbered) + 1)],
            )
        self.assertEqual(
            mapping["variables"],
            {
                field["label"]: mapping["commands"][field["command"]]
                for field in metadata["send_fields"]
            },
        )
        # Channel n is selected with command 200 + n; no other command may use those IDs.
        self.assertLess(max(mapping["commands"].values()), 201)

    def test_missing_status_header_generates_legacy_mapping(self):
        (self.repo / HEADERS[1]).unlink()
        result = self.run_cli("create-json-from-javascope-h")
        self.assertEqual(result.returncode, 0, result.stderr)
        mapping = json.loads(self.output.read_text())
        self.assertTrue(mapping["legacy_javascope_header"])
        self.assertIsNone(mapping["platform_state"])
        result = self.run_cli(
            "--endpoint",
            self.endpoint,
            "serve",
            "--interactive",
            "--channel-mapping",
            self.output,
            "--output",
            self.repo / "legacy-session",
            input="status\nshutdown\n",
        )
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_interactive_command(self):
        result = self.run_cli(
            "--endpoint",
            self.endpoint,
            "serve",
            "--interactive",
            "--output",
            self.repo / "interactive",
            input="create-json-from-javascope-h\nshutdown\n",
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("Created channel mapping", result.stdout)
        self.assertTrue(self.output.is_file())
