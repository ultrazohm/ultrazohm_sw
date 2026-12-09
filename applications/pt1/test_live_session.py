"""Session checks of the live launcher: recording finalization and viewer cleanup."""

import subprocess
from types import SimpleNamespace
from unittest.mock import MagicMock, patch

import pytest

from train_pt1_live import continuous_recording, open_viewer, run_training


def test_failed_run_stops_the_platform_and_finalizes_the_recording(tmp_path):
    uz = MagicMock()
    uz.recordings.return_value = [{"stream": "fast", "recording": 1}]
    uz.data_info.return_value = {"stop": 100}
    uz.status.side_effect = [
        {"logging": {"fast": {"phase": "recording", "handle": "all.recording.json"}}},
        {"logging": {"fast": {"phase": "complete"}}},
    ]
    with pytest.raises(RuntimeError, match="bench failed"), continuous_recording(
        uz, tmp_path
    ) as recording:
        assert recording == {"number": 1, "handle": "all.recording.json"}
        raise RuntimeError("bench failed")
    uz.start_logging.assert_called_once()
    # Stop first: every inverter is tristated before the recording is closed.
    assert [call[0] for call in uz.method_calls[-3:]] == ["stop", "stop_logging", "status"]


def test_launcher_hands_the_run_to_the_pmsm_bench():
    args, uz, viewer, process = (MagicMock() for _ in range(4))
    with patch("pmsm_bench.run_pmsm_training") as run:
        run_training(args, uz, viewer, process)
    run.assert_called_once_with(args, uz, viewer, process)


@pytest.mark.parametrize("failure_stage", ["startup", "attach", "training"])
def test_viewer_cleanup_on_failure(tmp_path, failure_stage):
    pytest.importorskip("ultrazohm_dataviewer")
    args = SimpleNamespace(
        output=tmp_path, viewer_endpoint="127.0.0.1:19741", endpoint="127.0.0.1:19740"
    )
    with patch("train_pt1_live.subprocess.Popen") as launch, patch(
        "train_pt1_live.wait_for_viewer"
    ) as ready, patch("train_pt1_live.attach_viewer") as attach, patch(
        "ultrazohm_dataviewer.Client"
    ) as client:
        process = launch.return_value
        process.poll.return_value = None
        process.wait.side_effect = [subprocess.TimeoutExpired("viewer", 5), 0]
        if failure_stage == "startup":
            ready.side_effect = RuntimeError("startup failed")
        elif failure_stage == "attach":
            attach.side_effect = RuntimeError("attach failed")
        with pytest.raises(RuntimeError, match=failure_stage), open_viewer(
            args, []
        ) as (viewer, running):
            assert running is process
            raise RuntimeError("training failed")
        process.terminate.assert_called_once()
        process.kill.assert_called_once()
        assert process.wait.call_count == 2
        if failure_stage != "startup":
            client.return_value.__exit__.assert_called_once()
