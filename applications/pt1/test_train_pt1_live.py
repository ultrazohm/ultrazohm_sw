"""Launcher checks that do not program hardware or require GUI dependencies."""

import io
import tempfile
import unittest
from contextlib import redirect_stderr
from pathlib import Path
from unittest.mock import MagicMock, patch

from pmsm_learner import PMSMDDPGLearner
from train_pt1_live import (
    completed_recording,
    configure_viewer,
    parse_args,
    viewer_supports_live,
    wait_until,
    wait_for_viewer,
)


class LiveLauncherTests(unittest.TestCase):
    @patch("train_pt1_live.time.sleep")
    def test_startup_rediscover_credentials_after_early_probe(self, sleep):
        process = MagicMock()
        process.poll.return_value = None
        unauthorized = RuntimeError("Invalid token")
        unauthorized.code = "unauthorized"
        clients = [MagicMock() for _ in range(3)]
        for client in clients:
            client.__enter__.return_value = client
        clients[0].status.side_effect = ConnectionRefusedError()
        clients[1].status.side_effect = unauthorized
        clients[2].status.return_value = {"runs": 0}
        factory = MagicMock(side_effect=clients)
        wait_for_viewer(factory, "127.0.0.1:19741", process, "viewer.log")
        self.assertEqual(factory.call_count, 3)
        for client in clients:
            client.status.assert_called_once()
            client.__exit__.assert_called_once()

    def test_startup_does_not_hide_application_errors(self):
        process = MagicMock()
        process.poll.return_value = None
        factory = MagicMock()
        factory.return_value.__enter__.return_value.status.side_effect = RuntimeError(
            "broken operation"
        )
        with self.assertRaisesRegex(RuntimeError, "broken operation"):
            wait_for_viewer(factory, "127.0.0.1:19741", process, "viewer.log")

    @patch("train_pt1_live.time.sleep")
    def test_waits_for_new_channel_mapping_before_assigning_live_plots(self, sleep):
        viewer = MagicMock()
        plots = PMSMDDPGLearner.plots
        channels = tuple(
            name
            for names in plots
            for name in names
            if not name.startswith("nn_update_")
        )
        viewer.list_runs.side_effect = [
            [{"handle": "upload-generation", "signals": ["JSO_nn_update_active"]}],
            [
                {
                    "handle": "training-generation",
                    "signals": [f"JSO_pmsm_{n}" for n in channels]
                    + ["JSO_nn_update_received", "JSO_nn_update_expected"],
                }
            ],
        ]
        configure_viewer(viewer, PMSMDDPGLearner)
        for call in viewer.add_signal.call_args_list:
            self.assertEqual(call.args[1], "training-generation")
            self.assertEqual(call.kwargs["view"], viewer.live_view.return_value)
        self.assertEqual(viewer.add_signal.call_count, len(channels) + 2)
        viewer.live_follow.assert_called_with(True)

    def test_finalization_failure_is_reported_before_learning(self):
        client = MagicMock()
        client.status.return_value = {
            "logging": {"fast": {"phase": "failed", "error": "disk full"}}
        }
        with self.assertRaisesRegex(RuntimeError, "disk full"):
            completed_recording(client)

    @patch("train_pt1_live.time.sleep")
    @patch("train_pt1_live.time.monotonic", side_effect=[0, 0, 31])
    def test_readiness_has_a_deadline(self, monotonic, sleep):
        with self.assertRaisesRegex(TimeoutError, "viewer"):
            wait_until(lambda: None, "viewer")


    def test_defaults_use_the_running_firmware_and_the_software_model(self):
        defaults = parse_args([])
        self.assertFalse(defaults.no_viewer or defaults.flash)
        self.assertEqual((defaults.algorithm, defaults.plant, defaults.mode),
                         ("pmsm_ddpg", "swmodel", "short"))
        self.assertEqual((defaults.rounds, defaults.passes, defaults.gradient_steps),
                         (20, 1, 3000))
        self.assertEqual((defaults.noise_sigma, defaults.overcurrent_penalty), (0.1, -30.0))
        self.assertEqual((defaults.batch_size, parse_args(["--mode", "sweep"]).batch_size,
                          parse_args(["--batch-size", "64"]).batch_size), (32, 256, 64))
        self.assertEqual((defaults.replay_size, defaults.max_failed_episodes, defaults.seed),
                         (None, 0, 1))
        self.assertIsNone(defaults.checkpoint)
        self.assertIn("pmsm-live-pmsm_ddpg-swmodel-", defaults.output.name)

    def test_backend_defaults_to_torch_and_a_checkpoint_keeps_its_backend(self):
        self.assertEqual(parse_args([]).backend, "torch")
        self.assertEqual(parse_args(["--backend", "jax", "--mode", "sweep"]).backend, "jax")
        with self.assertRaises(SystemExit):
            parse_args(["--backend", "numpy"])
        with tempfile.TemporaryDirectory() as run:
            # A checkpoint without the setting is from the PyTorch learner.
            parse_args(["--checkpoint", run])
            with self.assertRaises(SystemExit), redirect_stderr(io.StringIO()) as stderr:
                parse_args(["--checkpoint", run, "--backend", "jax"])
            self.assertIn("trained with --backend torch", stderr.getvalue())
            (Path(run) / "settings.json").write_text('{"backend": "jax"}')
            parse_args(["--checkpoint", run, "--backend", "jax"])
            with self.assertRaises(SystemExit), redirect_stderr(io.StringIO()) as stderr:
                parse_args(["--checkpoint", run])
            self.assertIn("cannot be continued with --backend torch", stderr.getvalue())
            # Both backends write the same network files: an evaluation takes either.
            parse_args(["--checkpoint", run, "--evaluate-only"])

    def test_cli_only_flash_and_real_plant_options(self):
        args = parse_args(["--no-viewer", "--flash", "--xsct", "/opt/xsct", "--plant", "real",
                           "--viewer-endpoint", "127.0.0.1:19740"])
        self.assertTrue(args.no_viewer and args.flash)
        self.assertEqual(args.plant, "real")
        self.assertIn("pmsm-live-pmsm_ddpg-real-", args.output.name)

    def test_sweep_and_td3_options(self):
        args = parse_args(["--mode", "sweep", "--passes", "3", "--algorithm", "pmsm_td3"])
        # TD3 gets the same noise as DDPG: 0.3 trips the 5 A limit on exploration alone.
        self.assertEqual((args.gradient_steps, args.passes), (1000, 3))
        # Sweep mode from random weights: P-controller warm-up, decaying noise, growing range.
        self.assertEqual((args.noise_sigma, args.noise_final, args.warmup_episodes,
                          args.reference_step), (0.2, 0.05, 3, 0.5))
        with tempfile.TemporaryDirectory() as run:
            real = parse_args(["--mode", "sweep", "--plant", "real", "--checkpoint", run])
        self.assertEqual((real.noise_sigma, real.noise_final, real.warmup_episodes,
                          real.reference_step), (0.06, 0.02, 0, 2.0))
        melody = parse_args(["--mode", "sweep", "--exploration", "melody"])
        self.assertEqual((args.exploration, melody.exploration, melody.noise_sigma,
                          melody.noise_final), ("gaussian", "melody", 0.08, 0.03))
        self.assertEqual((melody.gradient_steps, melody.replay_size), (5000, None))
        scheduled = parse_args(["--mode", "sweep", "--speed-schedule=0,0,100,-100,100"])
        self.assertEqual(scheduled.speed_schedule, (0.0, 0.0, 100.0, -100.0, 100.0))
        self.assertEqual(scheduled.sweep_speeds, (-100.0, 0.0, 100.0))  # evaluation
        with self.assertRaises(SystemExit):
            parse_args(["--speed-schedule=0,100"])  # short mode
        self.assertEqual((args.warmup_controller, args.actor_learning_rate), ("zero", 1e-4))
        self.assertEqual(parse_args(["--mode", "sweep", "--warmup-controller", "p",
                                     "--actor-learning-rate", "1e-3"]).warmup_controller, "p")
        self.assertEqual((args.reward, args.reward_bad), ("l1", 0.1))
        sigmoid = parse_args(["--mode", "sweep", "--reward", "sigmoid", "--reward-bad", "0.05"])
        self.assertEqual((sigmoid.reward, sigmoid.reward_bad), ("sigmoid", 0.05))
        with tempfile.TemporaryDirectory() as run:
            # A checkpoint without settings was trained with the l1 reward.
            parse_args(["--mode", "sweep", "--checkpoint", run])
            with self.assertRaises(SystemExit):
                parse_args(["--mode", "sweep", "--checkpoint", run, "--reward", "sigmoid"])
            parse_args(["--mode", "sweep", "--checkpoint", run, "--reward", "sigmoid",
                        "--evaluate-only"])
        self.assertEqual((args.integrator_gain, parse_args(
            ["--mode", "sweep", "--integrator-gain", "1e-4"]).integrator_gain), (1.0, 1e-4))
        with tempfile.TemporaryDirectory() as run:
            # A checkpoint without the setting was trained with the plain sum (gain 1); the
            # actor needs its gain for an evaluation as well.
            for extra in ([], ["--evaluate-only"]):
                with self.assertRaises(SystemExit):
                    parse_args(["--mode", "sweep", "--checkpoint", run, "--integrator-gain", "0",
                                *extra])
            (Path(run) / "settings.json").write_text('{"integrator_gain": 0.0001}')
            parse_args(["--mode", "sweep", "--checkpoint", run, "--integrator-gain", "1e-4"])
            with self.assertRaises(SystemExit):
                parse_args(["--mode", "sweep", "--checkpoint", run])
        with self.assertRaises(SystemExit):
            parse_args(["--mode", "sweep", "--integrator-gain", "1.5"])
        self.assertFalse(args.free_shaft)
        # A song as exploration signal: the catalog of the firmware build gives its index.
        self.assertEqual((args.exploration, args.song_index), ("gaussian", 0))
        with tempfile.TemporaryDirectory() as directory:
            catalog = Path(directory) / "uz_music_song_data.json"
            with patch("train_pt1_live.SONG_CATALOG", catalog):
                with self.assertRaises(SystemExit):  # no songs generated
                    parse_args(["--mode", "sweep", "--exploration", "song"])
                catalog.write_text('{"songs": [{"index": 0, "id": "DEMO"}, {"index": 1, "id": "B"}]}')
                song = parse_args(["--mode", "sweep", "--plant", "real", "--exploration", "song"])
                self.assertEqual((song.song_index, song.episode_seconds, song.gradient_steps),
                                 (0, 30.0, 3000))
                # Noise as for the melody.
                self.assertEqual((song.noise_sigma, song.noise_final), (0.06, 0.02))
                song = parse_args(["--mode", "sweep", "--exploration", "song", "--song", "B",
                                   "--episode-seconds", "12.5"])
                self.assertEqual((song.song_index, song.gradient_steps), (1, 1250))
                # The name of the audio file: its extension and the case do not matter.
                for name in ("b", "B.mp3", "demo.MP3"):
                    song = parse_args(["--mode", "sweep", "--exploration", "song", "--song", name])
                    self.assertEqual(song.song_index, 0 if "demo" in name else 1)
                for refused in (["--song", "C"], ["--episode-seconds", "0.5"],
                                ["--episode-seconds", "601"]):
                    with self.assertRaises(SystemExit):
                        parse_args(["--mode", "sweep", "--exploration", "song", *refused])
                with self.assertRaises(SystemExit):
                    parse_args(["--mode", "short", "--exploration", "song"])
                # A song file is loaded at the start of the run: no catalog entry needed.
                audio = Path(directory) / "tune.mp3"
                audio.write_bytes(b"x")
                loaded = parse_args(["--mode", "sweep", "--exploration", "song",
                                     "--song-file", str(audio)])
                self.assertEqual((loaded.song_file, loaded.song_index), (audio, 0))
                for refused in (["--song-file", str(audio), "--song", "B"],
                                ["--song-file", str(Path(directory) / "missing.mp3")]):
                    with self.assertRaises(SystemExit):
                        parse_args(["--mode", "sweep", "--exploration", "song", *refused])
            with self.assertRaises(SystemExit):  # only with the song exploration
                parse_args(["--mode", "sweep", "--song-file", str(audio)])
        self.assertTrue(args.catch_to_standstill)
        free = ["--mode", "sweep", "--plant", "real", "--free-shaft"]
        self.assertFalse(parse_args([*free, "--catch-to-standstill=false"]).catch_to_standstill)
        self.assertTrue(parse_args([*free, "--catch-to-standstill", "true"]).catch_to_standstill)
        for refused in ([*free, "--catch-to-standstill=maybe"],
                        ["--mode", "sweep", "--catch-to-standstill=false"]):
            with self.assertRaises(SystemExit):
                parse_args(refused)
        self.assertFalse(args.async_training)
        self.assertTrue(parse_args(["--mode", "sweep", "--async-training"]).async_training)
        with self.assertRaises(SystemExit):
            parse_args(["--mode", "short", "--async-training"])
        self.assertEqual((args.weight_upload, parse_args(
            ["--mode", "sweep", "--weight-upload", "block"]).weight_upload), ("fields", "block"))
        free = parse_args(["--mode", "sweep", "--plant", "real", "--free-shaft"])
        # Five episodes per pass from standstill; the evaluation keeps the sweep speeds.
        self.assertTrue(free.free_shaft)
        self.assertEqual((free.speed_schedule, len(free.sweep_speeds)), ((0.0,) * 5, 19))
        free = parse_args(["--mode", "sweep", "--plant", "real", "--free-shaft",
                           "--free-shaft-episodes", "2", "--sweep-speeds=-300,300"])
        self.assertEqual((free.speed_schedule, free.sweep_speeds), ((0.0, 0.0), (-300.0, 300.0)))
        self.assertIsNone(args.speed_schedule)
        with self.assertRaises(SystemExit):
            parse_args(["--mode", "sweep", "--plant", "real", "--free-shaft",
                        "--free-shaft-episodes", "0"])
        for refused in (["--mode", "sweep", "--plant", "swmodel"], ["--mode", "short", "--plant", "real"],
                        ["--mode", "sweep", "--plant", "real", "--manual-arm"]):
            with self.assertRaises(SystemExit):
                parse_args([*refused, "--free-shaft"])
        self.assertFalse(args.actor_output_zero)
        self.assertEqual((args.trips_per_update, parse_args(
            ["--mode", "sweep", "--trips-per-update", "10"]).trips_per_update), (1, 10))
        self.assertEqual((args.critic_only_episodes,
                          parse_args(["--mode", "sweep", "--critic-only-episodes", "3"])
                          .critic_only_episodes), (0, 3))
        self.assertTrue(parse_args(["--actor-output-zero"]).actor_output_zero)
        with tempfile.TemporaryDirectory() as run, self.assertRaises(SystemExit):
            parse_args(["--checkpoint", run, "--actor-output-zero"])
        short = parse_args([])
        self.assertEqual((short.noise_final, short.warmup_episodes, short.reference_step),
                         (0.1, 0, 2.0))
        with self.assertRaises(SystemExit):
            parse_args(["--warmup-episodes", "2"])  # short mode
        # The real plant explores with less noise unless it is given.
        self.assertEqual(parse_args(["--plant", "real"]).noise_sigma, 0.03)
        self.assertEqual(parse_args(["--plant", "real", "--noise-sigma", "0.1"]).noise_sigma, 0.1)
        args = parse_args(["--mode", "sweep", "--gradient-steps", "500", "--noise-sigma", "0.05",
                           "--overcurrent-penalty", "-50", "--max-failed-episodes", "20",
                           "--replay-size", "1000", "--seed", "16777215"])
        self.assertEqual((args.gradient_steps, args.noise_sigma, args.overcurrent_penalty),
                         (500, 0.05, -50.0))
        self.assertEqual(args.noise_final, 0.05)  # a given sigma alone stays constant
        self.assertEqual((args.max_failed_episodes, args.replay_size, args.seed),
                         (20, 1000, 16_777_215))

    def test_manual_arm_needs_the_viewer(self):
        self.assertFalse(parse_args([]).manual_arm)
        self.assertTrue(parse_args(["--manual-arm", "--plant", "real"]).manual_arm)

    def test_rejects_conflicting_options(self):
        for argv in (["--viewer-endpoint", "127.0.0.1:19740"],
                     ["--manual-arm", "--no-viewer", "--viewer-endpoint", "127.0.0.1:19740"],
                     ["--xsct", "/opt/xsct"],
                     ["--algorithm", "dqn"],
                     ["--noise-sigma", "0"],
                     ["--noise-sigma", "1.5"],
                     ["--overcurrent-penalty", "1"],
                     ["--overcurrent-penalty", "nan"],
                     ["--max-failed-episodes", "-1"],
                     ["--rounds", "0"],
                     ["--passes", "0"],
                     ["--gradient-steps", "0"],
                     ["--replay-size", "0"],
                     ["--seed", "0"],
                     ["--seed", "16777216"],
                     ["--checkpoint", "/nonexistent/run"]):
            with self.assertRaises(SystemExit), patch("sys.stderr"):
                parse_args(argv)

    def test_detects_viewer_without_gui_live(self):
        import argparse

        def viewer(with_live):
            parser = argparse.ArgumentParser()
            gui = parser.add_subparsers().add_parser("gui")
            gui.add_argument("--live-repo")
            if with_live:
                gui.add_argument("--live", action="store_true")
            return parser

        # An old viewer only has --live-repo, which argparse would let --live abbreviate.
        self.assertFalse(viewer_supports_live(viewer(False)))
        self.assertTrue(viewer_supports_live(viewer(True)))

    def test_sweep_speeds_default_to_both_directions_and_can_be_shortened(self):
        self.assertEqual(parse_args([]).sweep_speeds, tuple(float(s) for s in range(-900, 1000, 100)))
        self.assertEqual(parse_args(["--sweep-speeds=-300,0,300"]).sweep_speeds, (-300.0, 0.0, 300.0))
        for value in ("1200", "fast", ""):
            with self.assertRaises(SystemExit), patch("sys.stderr"):
                parse_args([f"--sweep-speeds={value}"])

    def test_evaluate_only_needs_an_actor_and_csv_actors_are_evaluation_only(self):
        import tempfile

        with tempfile.TemporaryDirectory() as directory:
            args = parse_args(["--evaluate-only", "--checkpoint", directory])
            self.assertTrue(args.evaluate_only)
            self.assertTrue(parse_args(["--evaluate-only", "--actor-csv", directory]).evaluate_only)
            for argv in (["--evaluate-only"],
                         ["--actor-csv", directory],
                         ["--evaluate-only", "--actor-csv", directory, "--checkpoint", directory],
                         ["--evaluate-only", "--actor-csv", "/nonexistent/actor"]):
                with self.assertRaises(SystemExit), patch("sys.stderr"):
                    parse_args(argv)

    def test_real_plant_refuses_a_checkpoint_without_a_clean_evaluation(self):
        import json
        import tempfile
        from pathlib import Path

        from train_pt1_live import require_checkpoint_for_plant

        with tempfile.TemporaryDirectory() as directory:
            real = ["--plant", "real", "--checkpoint", directory]
            with self.assertRaisesRegex(SystemExit, "no evaluation.json"):
                require_checkpoint_for_plant(parse_args(real))
            # The same checkpoint is fine for the software model, and with --force.
            require_checkpoint_for_plant(parse_args(["--checkpoint", directory]))
            require_checkpoint_for_plant(parse_args([*real, "--force"]))
            episode = {"episode": 1, "speed_rpm": 0.0, "tripped": False, "limited": 0.64}
            report = Path(directory) / "evaluation.json"
            report.write_text(json.dumps({"episodes": [episode]}))
            with self.assertRaisesRegex(SystemExit, "chatters there"):
                require_checkpoint_for_plant(parse_args(real))
            report.write_text(json.dumps({"episodes": [{**episode, "limited": 0.0}]}))
            require_checkpoint_for_plant(parse_args(real))
            require_checkpoint_for_plant(parse_args([*real, "--evaluate-only"]))

if __name__ == "__main__":
    unittest.main()
