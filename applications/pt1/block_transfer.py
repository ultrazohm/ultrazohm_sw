#!/usr/bin/env python3
"""Block transfer from the host to the R5 of the UltraZohm: actor parameters and songs.

The firmware takes blocks on a TCP port of its own (vitis/software/shared/
uz_block_transfer_shared.h): target, length and CRC-32, then the payload. The A53 writes the
payload into memory that the R5 reads; the R5 checks the CRC-32 and hands the block to its
target. The reply tells whether the target took it. Unlike the send fields, the path has
flow control, an end-to-end check and no limit of one value per control interval.

    with BlockTransfer("192.168.1.233") as transfer:
        transfer.send(TARGET_ACTOR["pmsm_ddpg"], parameters_payload(parameters, info))
        transfer.send(TARGET_SONG, song_payload(pcm))

Check of the path on a board (the platform has to be idle, no episode running):

    python block_transfer.py --device 192.168.1.233 --silence 30
    python block_transfer.py --device 192.168.1.233 --song music/audio/my_song.mp3
    python block_transfer.py --device 192.168.1.233 --parameters pmsm_ddpg
"""
import argparse
import socket
import struct
import sys
import time
import zlib
from pathlib import Path

import numpy as np

# vitis/software/shared/uz_block_transfer_shared.h
PORT = 1001
MAGIC = 0x54425A55
TARGET_ACTOR = {"dqn": 1, "ddpg": 2, "pmsm_ddpg": 3}
TARGET_SONG = 16
PARAMETER_AREA_BYTES = 0x00010000
DATA_AREA_BYTES = 0x02000000
SONG_AREA_BYTES = DATA_AREA_BYTES - PARAMETER_AREA_BYTES
SONG_HEADER_BYTES = 8  # UZ_ACTOR_BLOCK_SONG_HEADER_BYTES
SEND_CHUNK_BYTES = 65536
SAMPLE_RATE_HZ = 10_000


def max_song_frames(channels=2):
    """Longest song that fits the song part of the data area, in frames."""
    return (SONG_AREA_BYTES - SONG_HEADER_BYTES) // (2 * channels)
# RL-Explore value of the song that was loaded at runtime (UZ_PMSM_REPLAY_EXPLORE_LOADED_SONG).
EXPLORE_LOADED_SONG = 1000
STATUS = {
    0: "ok",
    1: "bad header or wrong order of the commands",
    2: "unknown target: the firmware on the board has no such consumer",
    3: "length does not fit the target",
    4: "busy: an episode or an upload through the send fields is running",
    5: "CRC error: the R5 read other data than the host sent",
    6: "the target refused the content",
    7: "the R5 did not answer the A53 in time",
    8: "the payload did not arrive completely at the A53",
}


class BlockTransferError(RuntimeError):
    """A block was not taken; status is the code of the firmware (None: no reply at all)."""

    def __init__(self, message, status=None):
        super().__init__(message)
        self.status = status


def parameters_payload(parameters, info=None):
    """Actor parameters as the firmware stores them: per layer the weights, then the biases,
    as little-endian float32. parameters is the list of pt1_learner.parameters()."""
    if info is not None:
        from update_parameters_prototype import validate_parameters

        validate_parameters(parameters, info)
    values = np.concatenate([np.asarray(layer[kind], dtype="<f4").reshape(-1)
                             for layer in parameters for kind in ("weights", "bias")])
    if not np.isfinite(values).all():
        raise ValueError("Parameters must be finite")
    return values.tobytes()


def parameters_payload_size(target):
    """A payload of zeros for this actor: its length is that of every parameter block."""
    from update_parameters_prototype import network_info

    info = network_info(target)
    return bytes(4 * sum(layer["inputs"] * layer["neurons"] + layer["neurons"]
                         for layer in info["layers"]))


def song_payload(pcm):
    """A song for the music player: channels, frames, then the int16 frames.

    pcm is an int16 array of shape (frames, channels) with one or two channels, as
    music.convert_music.frames() returns it."""
    pcm = np.asarray(pcm)
    if pcm.dtype != np.int16 or pcm.ndim != 2 or pcm.shape[1] not in (1, 2) or pcm.shape[0] < 1:
        raise ValueError("A song is an int16 array of shape (frames, 1 or 2)")
    payload = struct.pack("<II", pcm.shape[1], pcm.shape[0]) + pcm.astype("<i2").tobytes()
    if len(payload) > SONG_AREA_BYTES:
        seconds = (SONG_AREA_BYTES - SONG_HEADER_BYTES) / (2 * pcm.shape[1] * 10_000)
        raise ValueError(f"The song is too long for the board: at most {seconds:.0f} s with "
                         f"{pcm.shape[1]} channel(s)")
    return payload


def host_of(device):
    """Host name of a 'host:port' device address of the JavaScope connection."""
    return device.rsplit(":", 1)[0] if ":" in device else device


class BlockTransfer:
    """Connection to the block transfer port of the board; sends any number of blocks."""

    def __init__(self, host, port=PORT, timeout=10.0):
        self.address = (host, port)
        self.timeout = timeout
        self.socket = None
        # Of the last block: seconds until the payload was handed to the network, and seconds
        # from then to the reply (the rest of the transfer and the check on the R5).
        self.send_seconds = 0.0
        self.reply_seconds = 0.0

    def __enter__(self):
        return self

    def __exit__(self, *_exception):
        self.close()

    def connect(self):
        if self.socket is None:
            try:
                self.socket = socket.create_connection(self.address, timeout=self.timeout)
            except OSError as error:
                raise BlockTransferError(
                    f"No block transfer at {self.address[0]}:{self.address[1]} ({error}): the "
                    "firmware on the board has to be built from this checkout") from error
            self.socket.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)

    def close(self):
        if self.socket is not None:
            try:
                self.socket.close()
            finally:
                self.socket = None

    def send(self, target, payload, timeout=None):
        """Send one block and wait until the R5 has taken it; returns the seconds it took.

        timeout is the time for the reply after the payload is sent (default: the connection
        timeout plus the time the R5 needs for the CRC-32 of a large block)."""
        payload = bytes(payload)
        if not payload:
            raise ValueError("A block needs a payload")
        self.connect()
        if timeout is None:
            timeout = self.timeout + len(payload) / 1e6
        start = time.perf_counter()
        try:
            self.socket.settimeout(self.timeout)
            self.socket.sendall(struct.pack("<IIII", MAGIC, target, len(payload),
                                            zlib.crc32(payload)))
            # In pieces: the timeout of sendall is for all of its data, and a song may take
            # longer than that. The board only has to keep taking data.
            for offset in range(0, len(payload), SEND_CHUNK_BYTES):
                self.socket.sendall(payload[offset:offset + SEND_CHUNK_BYTES])
            sent = time.perf_counter()
            self.socket.settimeout(timeout)
            reply = b""
            while len(reply) < 8:
                part = self.socket.recv(8 - len(reply))
                if not part:
                    raise BlockTransferError("The board closed the connection without a reply")
                reply += part
        except OSError as error:
            self.close()
            raise BlockTransferError(f"Block transfer failed: {error}") from error
        except BlockTransferError:
            self.close()
            raise
        magic, status = struct.unpack("<II", reply)
        if magic != MAGIC:
            self.close()
            raise BlockTransferError("The reply is not from the block transfer of the firmware")
        if status != 0:
            # The board closes the connection after a block that it did not read to its end.
            self.close()
            raise BlockTransferError(
                f"Block for target {target} not taken: {STATUS.get(status, f'status {status}')}",
                status)
        end = time.perf_counter()
        self.send_seconds, self.reply_seconds = sent - start, end - sent
        return end - start


def load_song(path, start_s=0.0, duration_s=None):
    """Convert an audio file as music/convert_music.py does and return its frames."""
    sys.path.insert(0, str(Path(__file__).with_name("music")))
    import convert_music

    return convert_music.frames(convert_music.decode(Path(path), start_s, duration_s))


def check_parameters(transfer, target, repeat, seed=1):
    """Send random parameter sets of an actor and, last, one of zeros; returns the seconds of
    every transfer. The actor on the board ends with zeros, i.e. it outputs 0 V."""
    from update_parameters_prototype import network_info

    info = network_info(target)
    rng = np.random.default_rng(seed)
    shapes = [(layer["inputs"] * layer["neurons"], layer["neurons"]) for layer in info["layers"]]
    seconds = []
    for number in range(repeat + 1):
        scale = 0.0 if number == repeat else 0.1
        parameters = [{"weights": (scale * rng.standard_normal(weights)).tolist(),
                       "bias": (scale * rng.standard_normal(bias)).tolist()}
                      for weights, bias in shapes]
        seconds.append(transfer.send(TARGET_ACTOR[target], parameters_payload(parameters, info)))
    return seconds


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--device", required=True, help="address of the board, e.g. 192.168.1.233")
    parser.add_argument("--port", type=int, default=PORT)
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--silence", type=float, metavar="SECONDS",
                       help="load a silent song of this length: checks the path and its speed")
    group.add_argument("--song", type=Path, help="convert this audio file and load it as the song")
    group.add_argument("--parameters", choices=sorted(TARGET_ACTOR), metavar="ACTOR",
                       help="replace the parameters of this actor (dqn, ddpg, pmsm_ddpg) with random "
                       "values --repeat times and with zeros at the end: checks the upload of the "
                       "weights and its speed. The actor then outputs 0 V until the next upload")
    parser.add_argument("--repeat", type=int, default=20,
                        help="with --parameters: number of random parameter sets (default: 20)")
    args = parser.parse_args(argv)
    if args.parameters is not None:
        with BlockTransfer(host_of(args.device), args.port) as transfer:
            seconds = check_parameters(transfer, args.parameters, max(args.repeat, 0))
        count = len(parameters_payload_size(args.parameters))
        milliseconds = 1000 * np.asarray(seconds)
        print(f"{len(seconds)} parameter sets of {args.parameters} ({count // 4} values, {count} bytes "
              f"each) taken by the R5: mean {milliseconds.mean():.1f} ms, min {milliseconds.min():.1f} ms, "
              f"max {milliseconds.max():.1f} ms per upload, including the check on the R5")
        return
    if args.silence is not None:
        pcm = np.zeros((round(args.silence * 10_000), 2), dtype=np.int16)
    else:
        pcm = load_song(args.song)
    payload = song_payload(pcm)
    with BlockTransfer(host_of(args.device), args.port) as transfer:
        seconds = transfer.send(TARGET_SONG, payload)
        sending, waiting = transfer.send_seconds, transfer.reply_seconds
    print(f"Loaded {pcm.shape[0] / 10_000:.1f} s of song, {len(payload) / 1e6:.2f} MB, in "
          f"{seconds:.2f} s ({len(payload) / 1e6 / seconds:.2f} MB/s, including the check on the R5)")
    # The host's send buffer holds a few hundred kB, so "sending" ends that much before the
    # board has everything; the rest of the transfer counts as waiting.
    print(f"  sending the payload: {sending:.2f} s; waiting for the reply after it: {waiting:.2f} s")


if __name__ == "__main__":
    try:
        main()
    except (BlockTransferError, ValueError) as error:
        raise SystemExit(str(error)) from error
