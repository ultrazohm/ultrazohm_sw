"""Host side of the block transfer to the R5, against a stand-in for the A53 server."""

import re
import socket
import struct
import threading
import zlib
from pathlib import Path

import numpy as np
import pytest

import block_transfer as bt
from pt1_learner import parameters
from pmsm_learner import make_pmsm_actor
from update_parameters_prototype import ROOT, network_info

HEADER = ROOT / "vitis/software/shared/uz_block_transfer_shared.h"
TARGETS_HEADER = (ROOT / "vitis/software/Baremetal/src/uz/uz_exported_actor/examples"
                  / "uz_actor_block_targets.h")
REPLAY_HEADER = TARGETS_HEADER.with_name("uz_actor_pmsm_replay.h")


class Board:
    """Reads blocks as the A53 does and answers with the scripted statuses; a status that
    is not 0 ends the connection, like on the board."""

    def __init__(self, statuses=(0,), reply_magic=bt.MAGIC, drop_after_header=False):
        self.statuses = list(statuses)
        self.reply_magic = reply_magic
        self.drop_after_header = drop_after_header
        self.blocks = []
        self.connections = 0
        self.server = socket.socket()
        self.server.bind(("127.0.0.1", 0))
        self.server.listen(4)
        self.port = self.server.getsockname()[1]
        self.thread = threading.Thread(target=self.serve, daemon=True)
        self.thread.start()

    def receive(self, connection, count):
        data = b""
        while len(data) < count:
            part = connection.recv(count - len(data))
            if not part:
                return None
            data += part
        return data

    def serve(self):
        while True:
            try:
                connection, _ = self.server.accept()
            except OSError:
                return
            self.connections += 1
            with connection:
                while True:
                    header = self.receive(connection, 16)
                    if header is None:
                        break
                    magic, target, length, crc32 = struct.unpack("<IIII", header)
                    if self.drop_after_header:
                        break
                    payload = self.receive(connection, length)
                    if payload is None:
                        break
                    self.blocks.append((magic, target, payload, crc32))
                    status = self.statuses.pop(0) if self.statuses else 0
                    connection.sendall(struct.pack("<II", self.reply_magic, status))
                    if status != 0:
                        break

    def close(self):
        self.server.close()


@pytest.fixture
def board():
    boards = []

    def make(**options):
        boards.append(Board(**options))
        return boards[-1]

    yield make
    for created in boards:
        created.close()


def macro(text, name):
    return int(re.search(rf"#define {name} (0x[0-9A-Fa-f]+|\d+)U?\b", text).group(1), 0)


def test_constants_match_the_firmware_headers():
    shared = HEADER.read_text()
    assert bt.PORT == macro(shared, "UZ_BLOCK_TRANSFER_TCP_PORT")
    assert bt.MAGIC == macro(shared, "UZ_BLOCK_TRANSFER_MAGIC") == struct.unpack("<I", b"UZBT")[0]
    assert bt.TARGET_ACTOR == {
        "dqn": macro(shared, "UZ_BLOCK_TRANSFER_TARGET_ACTOR_DQN"),
        "ddpg": macro(shared, "UZ_BLOCK_TRANSFER_TARGET_ACTOR_DDPG"),
        "pmsm_ddpg": macro(shared, "UZ_BLOCK_TRANSFER_TARGET_ACTOR_PMSM_DDPG")}
    assert bt.TARGET_SONG == macro(shared, "UZ_BLOCK_TRANSFER_TARGET_SONG")
    assert bt.PARAMETER_AREA_BYTES == macro(shared, "UZ_BLOCK_TRANSFER_PARAMETER_AREA_SIZE")
    assert bt.DATA_AREA_BYTES == macro(shared, "UZ_BLOCK_TRANSFER_DATA_SIZE")
    assert bt.SONG_HEADER_BYTES == macro(TARGETS_HEADER.read_text(), "UZ_ACTOR_BLOCK_SONG_HEADER_BYTES")
    assert bt.EXPLORE_LOADED_SONG == int(re.search(
        r"UZ_PMSM_REPLAY_EXPLORE_LOADED_SONG = (\d+)", REPLAY_HEADER.read_text()).group(1))
    # Every status of the firmware has a text.
    statuses = re.search(r"enum uz_block_transfer_status \{(.*?)\};", shared, re.DOTALL).group(1)
    assert sorted(bt.STATUS) == sorted(int(value) for value in re.findall(r"= (\d+)", statuses))
    # The data area ends with the DDR range of the R5, and its linker script stays below it.
    start = macro(shared, "UZ_BLOCK_TRANSFER_DATA_ADDRESS")
    assert start + bt.DATA_AREA_BYTES == 0x48000000
    script = (ROOT / "vitis/software/Baremetal/src/lscript.ld").read_text()
    origin, length = (int(value, 0) for value in re.search(
        r"psu_r5_ddr_0_MEM_0 : ORIGIN = (0x[0-9A-Fa-f]+), LENGTH = (0x[0-9A-Fa-f]+)", script).groups())
    assert origin + length <= start


def test_parameters_payload_is_in_the_upload_order_of_the_firmware():
    info = network_info("pmsm_ddpg")
    actor = make_pmsm_actor()
    values = np.frombuffer(bt.parameters_payload(parameters(actor), info), dtype="<f4")
    layers = parameters(actor)
    expected = layers[0]["weights"] + layers[0]["bias"] + layers[1]["weights"] + layers[1]["bias"]
    assert values.size == 770
    np.testing.assert_array_equal(values, np.asarray(expected, dtype=np.float32))
    # uz_nn order: weight [input, neuron], i.e. the transposed PyTorch matrix.
    assert values[1] == actor[0].weight.detach().numpy()[1, 0]
    broken = parameters(actor)
    broken[1]["bias"][0] = float("nan")
    with pytest.raises(ValueError):
        bt.parameters_payload(broken)
    with pytest.raises(ValueError):
        bt.parameters_payload(parameters(actor)[:1], info)


def test_song_payload_has_channels_frames_and_interleaved_samples():
    pcm = np.array([[1, -2], [3, -4], [32767, -32768]], dtype=np.int16)
    payload = bt.song_payload(pcm)
    assert struct.unpack("<II", payload[:8]) == (2, 3)
    np.testing.assert_array_equal(np.frombuffer(payload[8:], dtype="<i2"), pcm.reshape(-1))
    assert struct.unpack("<II", bt.song_payload(pcm[:, :1])[:8]) == (1, 3)
    for invalid in (pcm.astype(np.float32), pcm.reshape(-1), np.zeros((0, 2), np.int16),
                    np.zeros((4, 3), np.int16)):
        with pytest.raises(ValueError):
            bt.song_payload(invalid)
    too_long = np.zeros((bt.SONG_AREA_BYTES // 4, 2), dtype=np.int16)
    with pytest.raises(ValueError, match="too long"):
        bt.song_payload(too_long)
    assert len(bt.song_payload(too_long[:-2])) == bt.SONG_AREA_BYTES


def test_send_frames_blocks_with_their_crc_on_one_connection(board):
    server = board()
    with bt.BlockTransfer("127.0.0.1", server.port) as transfer:
        first = bytes(range(200))
        second = b"\x01\x02\x03\x04" * 30_000
        assert 0.0 <= transfer.send(3, first) < 5.0
        # Longer than one piece of the send loop: the time is still that of the transfer.
        assert len(second) > bt.SEND_CHUNK_BYTES
        assert 0.0 <= transfer.send(bt.TARGET_SONG, second) < 5.0
    assert server.blocks == [(bt.MAGIC, 3, first, zlib.crc32(first)),
                             (bt.MAGIC, bt.TARGET_SONG, second, zlib.crc32(second))]
    assert server.connections == 1
    with pytest.raises(ValueError):
        bt.BlockTransfer("127.0.0.1", server.port).send(3, b"")


def test_a_refused_block_raises_with_the_status_and_the_next_one_reconnects(board):
    server = board(statuses=[4, 0])
    transfer = bt.BlockTransfer("127.0.0.1", server.port)
    with pytest.raises(bt.BlockTransferError, match="busy") as error:
        transfer.send(3, b"abcd")
    assert error.value.status == 4 and transfer.socket is None
    transfer.send(3, b"abcd")
    assert server.connections == 2
    transfer.close()


def test_failures_of_the_connection_are_reported(board):
    silent = board(drop_after_header=True)
    with pytest.raises(bt.BlockTransferError, match="without a reply|failed"):
        bt.BlockTransfer("127.0.0.1", silent.port, timeout=2.0).send(3, b"abcd")
    foreign = board(reply_magic=0x12345678)
    with pytest.raises(bt.BlockTransferError, match="not from the block transfer"):
        bt.BlockTransfer("127.0.0.1", foreign.port).send(3, b"abcd")
    closed = socket.socket()
    closed.bind(("127.0.0.1", 0))
    port = closed.getsockname()[1]
    closed.close()
    with pytest.raises(bt.BlockTransferError, match="firmware on the board"):
        bt.BlockTransfer("127.0.0.1", port, timeout=1.0).send(3, b"abcd")


def test_parameter_check_sends_random_sets_and_leaves_zeros(board):
    server = board()
    with bt.BlockTransfer("127.0.0.1", server.port) as transfer:
        seconds = bt.check_parameters(transfer, "pmsm_ddpg", repeat=3)
    assert len(seconds) == 4 and all(0.0 <= value < 5.0 for value in seconds)
    payloads = [np.frombuffer(payload, dtype="<f4") for _, _, payload, _ in server.blocks]
    assert [target for _, target, _, _ in server.blocks] == [3] * 4
    assert all(values.size == 770 for values in payloads)
    assert len(bt.parameters_payload_size("pmsm_ddpg")) == 4 * 770
    # Different sets, so that an upload that is not taken cannot pass as the one before it.
    assert not np.array_equal(payloads[0], payloads[1]) and np.abs(payloads[0]).max() > 0
    assert not payloads[-1].any()


def test_host_of_a_device_address():
    assert bt.host_of("192.168.1.233:1000") == "192.168.1.233"
    assert bt.host_of("192.168.1.233") == "192.168.1.233"
