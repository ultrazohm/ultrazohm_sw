"""Fake-UltraZohm JavaScope device of the pendulum watch mode (wire protocol + catalog)."""

from __future__ import annotations

import json
import socket
import struct
import time
import urllib.request
import zipfile
from io import BytesIO

import numpy as np
import pytest

from applications.pendulum.pendulum import dataviewer_bridge as dvb


def _rows(n=dvb.SAMPLES, offset=0.0):
    rows = np.zeros((n, len(dvb.SIGNALS)))
    for k in range(n):
        rows[k, dvb.INDEX["time_s"]] = offset + 0.01 * (k + 1)
        rows[k, dvb.INDEX["pd_x"]] = 0.001 * k
        rows[k, dvb.INDEX["pd_theta"]] = 3.0 - 0.01 * k
        rows[k, dvb.INDEX["pd_episode"]] = 7
    return rows


def test_geometry_matches_ultrazohm_cli():
    # ultrazohm_cli on this branch: 20 channels, 1324-byte frames with 15 samples.
    assert dvb.CHANNELS == 20
    assert dvb.FRAME_BYTES == 1324
    assert len(set(dvb.SIGNALS)) == len(dvb.SIGNALS)
    for name in dvb.INITIAL_CHANNELS:
        assert name in dvb.INDEX


def test_frame_is_column_major_with_selected_channels():
    catalog = dvb.Catalog(0.01)
    protocol = dvb.Protocol(catalog)
    frame = protocol.frame(_rows())
    status, slow, channels, slow_ids = dvb.decode_frame(frame)
    assert len(frame) == dvb.FRAME_BYTES
    assert status >> 30 == 2 and status & 1  # control state, ready bit
    x_channel = dvb.INITIAL_CHANNELS.index("pd_x")
    theta_channel = dvb.INITIAL_CHANNELS.index("pd_theta")
    np.testing.assert_allclose(channels[x_channel], 0.001 * np.arange(15), atol=1e-7)
    np.testing.assert_allclose(channels[theta_channel], 3.0 - 0.01 * np.arange(15), atol=1e-6)
    np.testing.assert_array_equal(slow_ids, np.arange(15) % 3)
    np.testing.assert_allclose(slow[slow_ids == 1], _rows()[slow_ids == 1, dvb.INDEX["time_s"]], rtol=1e-6)
    np.testing.assert_allclose(slow[slow_ids == 2], 7)


def test_commands_select_channels_and_state():
    protocol = dvb.Protocol(dvb.Catalog())
    stream = b"".join(
        struct.pack("<If", c, v)
        for c, v in [(3, 0.0), (dvb.SELECT_FIRST, float(dvb.INDEX["reward"])), (1, 0.0), (2, 0.0)]
    )
    states = []
    # fragmented delivery
    for chunk in (stream[:5], stream[5:17], stream[17:]):
        for command, value in protocol.commands(chunk):
            protocol.apply(command, value)
            states.append(protocol.state)
    assert states == [0, 0, 1, 2]
    assert protocol.selected[0] == dvb.INDEX["reward"]
    # out-of-range or fractional selections are ignored
    protocol.apply(dvb.SELECT_FIRST + 1, 1e6)
    protocol.apply(dvb.SELECT_FIRST + 1, 1.5)
    assert protocol.selected[1] == dvb.INDEX[dvb.INITIAL_CHANNELS[1]]


def test_catalog_workspace_header(tmp_path):
    catalog = dvb.Catalog(0.01)
    resources = catalog.write(tmp_path)
    mapping = json.loads(resources["/channel-mapping.json"])
    assert mapping["channels"] == 20 and mapping["samples_per_packet"] == 15
    assert mapping["observables"]["JSO_pd_theta"] == dvb.INDEX["pd_theta"]
    assert mapping["variables"]["DDPG-Noise"] == dvb.COMMANDS["Set_Send_Field_1"]
    profile = json.loads(resources["/profile.json"])
    assert profile["sample_period_us"] == pytest.approx(10000.0)
    assert profile["initial_channels"]["1"] == "JSO_pd_x"
    with zipfile.ZipFile(BytesIO(resources["/dataviewer-workspace.zip"])) as archive:
        names = archive.namelist()
        header = archive.read("dataviewer-workspace/vitis/software/Baremetal/src/include/javascope.h").decode()
        defines = archive.read("dataviewer-workspace/vitis/software/FreeRTOS/defines.h").decode()
    assert "dataviewer-workspace/vitis/software/Baremetal/src/include/javascope_status.h" in names
    assert "JSO_pd_x=" in header and "GUI_BTN_ENDMARKER" in header and "DDPG-Noise," in header
    assert "#define JS_CHANNELS 20" in defines


def _free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def _recv_exact(sock, n, timeout=5.0):
    sock.settimeout(timeout)
    data = b""
    while len(data) < n:
        chunk = sock.recv(n - len(data))
        if not chunk:
            raise ConnectionError("closed")
        data += chunk
    return data


def test_tcp_client_receives_frames_and_commands_reach_simulation(tmp_path):
    server = dvb.DeviceServer(dvb.Catalog(0.01), tmp_path, "127.0.0.1", _free_port(), _free_port())
    bridge = dvb.DataViewerBridge(server)
    try:
        body = urllib.request.urlopen(f"http://127.0.0.1:{server.config_port}/channel-mapping.json", timeout=5).read()
        assert json.loads(body)["name"] == "mujoco-pendulum-cart"
        client = socket.create_connection(("127.0.0.1", server.port), timeout=5)
        deadline = time.monotonic() + 5
        while not server.connection()[1] and time.monotonic() < deadline:
            time.sleep(0.01)
        bridge.poll()  # adopt the new connection generation
        client.sendall(struct.pack("<If", dvb.SELECT_FIRST, float(dvb.INDEX["pd_episode"])))
        client.sendall(struct.pack("<If", dvb.COMMANDS["Set_Send_Field_1"], 0.25))
        client.sendall(struct.pack("<If", dvb.BUTTON_PUSH, 1.0))
        received = []
        deadline = time.monotonic() + 5
        while len(received) < 3 and time.monotonic() < deadline:
            received += bridge.poll()
            time.sleep(0.01)
        assert (dvb.COMMANDS["Set_Send_Field_1"], 0.25) in received
        assert (dvb.BUTTON_PUSH, 1.0) in received
        assert bridge.protocol.selected[0] == dvb.INDEX["pd_episode"]
        for k, row in enumerate(np.vstack([_rows(), _rows(offset=0.15)])):
            bridge.sample(row)
        frames = [_recv_exact(client, dvb.FRAME_BYTES) for _ in range(2)]
        for frame in frames:
            status, _slow, channels, slow_ids = dvb.decode_frame(frame)
            assert status >> 30 == 2
            np.testing.assert_allclose(channels[0], 7.0)  # CH1 re-selected to pd_episode
            assert set(np.unique(slow_ids)) <= {0, 1, 2}
        client.close()
    finally:
        server.close()
