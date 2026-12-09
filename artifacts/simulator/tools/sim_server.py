"""JavaScope device simulator around libsim.so (firmware actor, sequencer and upload in the loop).

Usage: python sim_server.py PORT [CURRENT_SCALE]. Build libsim.so with ./build.sh first.
"""
import ctypes
import pathlib
import select
import socket
import struct
import sys
import time

import numpy as np

CHANNELS, SAMPLES, SLOW = 40, 15, 18
lib = ctypes.CDLL(str(pathlib.Path(__file__).resolve().parent / "libsim.so"))
lib.sim_packet.restype = ctypes.c_uint32
lib.sim_packet.argtypes = [ctypes.POINTER(ctypes.c_float), ctypes.c_int, ctypes.POINTER(ctypes.c_uint32),
                           ctypes.POINTER(ctypes.c_float), ctypes.c_int, ctypes.POINTER(ctypes.c_int)]
lib.sim_set_trip_scale.argtypes = [ctypes.c_float]
lib.sim_init()


def serve(port, trip_scale):
    lib.sim_set_trip_scale(trip_scale)
    server = socket.socket()
    server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    server.bind(("127.0.0.1", port))
    server.listen(1)
    print(f"sim: listening on {port}", flush=True)
    slow = 0
    while True:
        conn, _ = server.accept()
        conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        pending = bytearray()
        commands = 0
        samples = np.zeros((SAMPLES, CHANNELS), dtype=np.float32)
        next_time = time.monotonic()
        try:
            while True:
                while select.select([conn], [], [], 0)[0]:
                    data = conn.recv(65536)
                    if not data:
                        raise ConnectionError("closed")
                    pending += data
                count = min(len(pending) // 8, SAMPLES)
                ids = (ctypes.c_uint32 * SAMPLES)()
                values = (ctypes.c_float * SAMPLES)()
                for k in range(count):
                    ids[k], values[k] = struct.unpack_from("<If", pending, 8 * k)
                consumed = ctypes.c_int(0)
                status = lib.sim_packet(samples.ctypes.data_as(ctypes.POINTER(ctypes.c_float)), SAMPLES, ids, values,
                                        count, ctypes.byref(consumed))
                del pending[:8 * consumed.value]
                commands += consumed.value
                slow_ids = np.arange(slow, slow + SAMPLES, dtype=np.float32) % SLOW
                slow = (slow + SAMPLES) % SLOW
                conn.sendall(struct.pack("<I", status) + np.zeros(SAMPLES, np.float32).tobytes()
                             + np.ascontiguousarray(samples.T).tobytes() + slow_ids.tobytes())
                next_time += SAMPLES / 10000.0
                delay = next_time - time.monotonic()
                if delay > 0:
                    time.sleep(delay)
                elif delay < -0.5:
                    next_time = time.monotonic()
        except (ConnectionError, OSError) as error:
            print(f"sim: connection ended ({error}); {commands} commands", flush=True)
        finally:
            conn.close()


if __name__ == "__main__":
    serve(int(sys.argv[1]), float(sys.argv[2]) if len(sys.argv) > 2 else 1.0)
