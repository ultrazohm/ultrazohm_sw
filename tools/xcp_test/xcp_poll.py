#!/usr/bin/env python3
"""
xcp_poll.py - dead-simple XCP-over-UDP test client for the UltraZohm Option Z
slave (XCPlite engine on the R5, A53 UDP<->OCM gateway).

Purpose
-------
Verify the XCP path END TO END *without CANape and without an A2L file*: open a
UDP socket, send an XCP CONNECT, then read any R5 variable by name (resolved
from Baremetal.elf) with SHORT_UPLOAD, stream one through a real DAQ list, or
run the DAQ throughput stress and print the ECU-side loss counters afterwards.

Requirements
------------
- Python 3.7+ (standard library only -- no pip installs).
- Both apps flashed from this branch: Baremetal with UZ_XCP_ENABLE 1 and
  FreeRTOS with LOGGING_PATH_XCP_R5_GATEWAY 1, board reachable over the network.
- The board's IP address: the A53 prints the XCP endpoint on the serial console
  once the network is up (see docs/source/guide/XCP/XCP_testing.rst).

Usage
-----
    python xcp_poll.py --ip 192.168.1.42                # connectivity: CONNECT only
    python xcp_poll.py --ip 192.168.1.42 --watch uz_xcp_control_cycle_count:u32
    python xcp_poll.py --ip 192.168.1.42 --daq          # DAQ smoke test
    python xcp_poll.py --ip 192.168.1.42 --stress       # DAQ throughput stress
    python xcp_poll.py --ip 192.168.1.42 --stress --stress-bytes 4000 --daq-seconds 60

With no mode flag it only CONNECTs and prints MAX_CTO/MAX_DTO -- that already
proves the UDP + gateway + OCM + engine round trip.

Symbol names are resolved from the freshly built R5 ELF with the Vitis 'nm'
tool (--elf / --nm to override); an address can also be given as 0xADDR.
"""

import argparse
import os
import socket
import struct
import subprocess
import sys
import time

# --- XCP command / response codes -------------------------------------------
XCP_CONNECT = 0xFF
XCP_DISCONNECT = 0xFE
XCP_SHORT_UPLOAD = 0xF4
PID_RES = 0xFF   # positive response
PID_ERR = 0xFE   # error response
PID_EV = 0xFD    # event packet (async)
PID_SERV = 0xFC  # service request packet (async, e.g. SERV_TEXT)

# --- DAQ event channels of the Option Z R5 slave ----------------------------
# Created in uz_xcp_init() (uz/uz_xcp/uz_xcp.c) and declared in CANape/UZ_XCP/uz.A2L.
# Channel 0 runs at the control-ISR rate, 1..4 are derived time slices.
R5_EVENT_NAMES = {0: "DAQ_R5", 1: "daq_1ms", 2: "daq_10ms",
                  3: "daq_100ms", 4: "daq_1s"}

# Repo-relative default locations (this file lives in <repo>/tools/xcp_test/).
_REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
DEFAULT_ELF_R5 = os.path.join(
    _REPO, "vitis", "workspace", "Baremetal", "Debug", "Baremetal.elf")
DEFAULT_ELF = DEFAULT_ELF_R5  # the Option Z slave is the R5: its ELF holds the symbols
DEFAULT_NM_R5 = r"C:\Xilinx\Vitis\2022.2\gnu\armr5\nt\gcc-arm-none-eabi\bin\armr5-none-eabi-nm.exe"
DEFAULT_NM = DEFAULT_NM_R5


def iter_tl_frames(data):
    """Yield XCP packets from a UDP payload of concatenated TL frames
    ([len u16 LE][ctr u16 LE][packet])+ -- DAQ segments carry several."""
    off = 0
    while off + 4 <= len(data):
        dlc = struct.unpack_from("<H", data, off)[0]
        if dlc == 0 or off + 4 + dlc > len(data):
            break  # padding / malformed tail
        yield data[off + 4: off + 4 + dlc]
        off += 4 + dlc


WATCH_TYPES = {  # name -> (struct fmt, size bytes)
    "u8": ("<B", 1), "i8": ("<b", 1), "u16": ("<H", 2), "i16": ("<h", 2),
    "u32": ("<I", 4), "i32": ("<i", 4), "f32": ("<f", 4), "f64": ("<d", 8),
}


def nm_lookup(elf, nm, names):
    """Resolve symbol names -> address from an ELF via nm (for --watch).
    Tries the given nm, then the armr5 nm (for R5 ELFs), then PATH 'nm'."""
    if not (elf and os.path.isfile(elf)) or not names:
        return {}
    candidates = [c for c in (nm, DEFAULT_NM_R5, "nm")
                  if c and (c == "nm" or os.path.isfile(c))]
    want = set(names)
    for tool in candidates:
        try:
            out = subprocess.check_output([tool, elf], text=True, stderr=subprocess.DEVNULL)
        except (OSError, subprocess.CalledProcessError):
            continue
        found = {}
        for line in out.splitlines():
            p = line.split()
            if len(p) >= 3 and p[2] in want:
                try:
                    found[p[2]] = int(p[0], 16)
                except ValueError:
                    pass
        if found:
            return found
    return {}


def parse_watch(specs, elf, nm):
    """'name:u32' or '0xADDR:f32' -> [(label, addr, fmt, size)]. Default type f32.
    Names are resolved from `elf`; unresolved names are also tried against the
    R5 Baremetal.elf (the Option Z slave) as a convenience."""
    names = [s.partition(":")[0] for s in specs if not s.lower().startswith("0x")]
    syms = nm_lookup(elf, nm, names) if names else {}
    left = [n for n in names if n not in syms]
    if left and os.path.abspath(elf) != os.path.abspath(DEFAULT_ELF_R5):
        extra = nm_lookup(DEFAULT_ELF_R5, nm, left)
        if extra:
            print("[i] resolved from %s: %s" % (os.path.basename(DEFAULT_ELF_R5),
                                                ", ".join(sorted(extra))))
            syms.update(extra)
    out = []
    for sp in specs:
        body, _, typ = sp.partition(":")
        typ = (typ or "f32").lower()
        if typ not in WATCH_TYPES:
            print("[!] unknown type '%s' in '%s' (using f32)" % (typ, sp))
            typ = "f32"
        fmt, size = WATCH_TYPES[typ]
        if body.lower().startswith("0x"):
            a = int(body, 16)
        elif body in syms:
            a = syms[body]
        else:
            print("[x] cannot resolve '%s' (not 0xADDR and not in --elf)" % body)
            continue
        out.append((sp, a, fmt, size))
    return out


class XcpUdp:
    """Minimal XCP-on-UDP master. Transport header = <LEN u16><CTR u16> little-endian."""

    def __init__(self, ip, port, timeout=1.0):
        self.addr = (ip, port)
        self.ctr = 0
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.settimeout(timeout)
        # Called with the transport counter of every frame the command and
        # drain paths receive (DTOs they skip included), so that a CtrCheck
        # can follow the whole stream, not only the frames of a receive loop.
        self.frame_observer = None

    def _observe(self, data):
        if self.frame_observer is not None:
            off = 0
            while off + 4 <= len(data):
                dlc, ctr = struct.unpack_from("<HH", data, off)
                if dlc == 0 or off + 4 + dlc > len(data):
                    break
                self.frame_observer(ctr)
                off += 4 + dlc

    def close(self):
        self.sock.close()

    def _command(self, packet, retries=3):
        """Send one XCP packet, return the response packet (header stripped).
        Each attempt ends after the socket timeout even while DAQ runs: the
        DAQ datagrams keep every single recv short, so the socket timeout
        alone would wait forever for a lost response."""
        wait_s = self.sock.gettimeout() or 1.0
        for _ in range(retries):
            hdr = struct.pack("<HH", len(packet), self.ctr & 0xFFFF)
            self.ctr += 1
            self.sock.sendto(hdr + packet, self.addr)
            deadline = time.monotonic() + wait_s
            # A datagram may hold several concatenated TL frames (e.g. a DAQ
            # segment). Skip DAQ (pid < 0xFC) and async EV/SERV; return RES/ERR.
            try:
                while True:
                    data, _src = self.sock.recvfrom(4096)
                    self._observe(data)
                    for pkt in iter_tl_frames(data):
                        if pkt[0] in (PID_RES, PID_ERR):
                            return pkt
                    if time.monotonic() > deadline:
                        break
            except socket.timeout:
                pass
        raise TimeoutError("no XCP response (is the board up and the IP correct?)")

    def connect(self):
        resp = self._command(bytes([XCP_CONNECT, 0x00]))
        if resp[0] != PID_RES:
            raise RuntimeError("CONNECT rejected by slave (resp=0x%02X)" % resp[0])
        # resp: [0xFF, resource, commModeBasic, maxCto, maxDto(2 LE), protoVer, transVer]
        info = {"max_cto": resp[3] if len(resp) > 3 else 0,
                "max_dto": struct.unpack_from("<H", resp, 4)[0] if len(resp) >= 6 else 0}
        return info

    def disconnect(self):
        try:
            self._command(bytes([XCP_DISCONNECT]), retries=1)
        except TimeoutError:
            pass

    def short_upload(self, address, size, ext=0):
        """XCP SHORT_UPLOAD: read `size` bytes at `address`. Returns raw bytes."""
        packet = bytes([XCP_SHORT_UPLOAD, size & 0xFF, 0x00, ext & 0xFF]) + \
            struct.pack("<I", address & 0xFFFFFFFF)
        resp = self._command(packet)
        if resp[0] != PID_RES:
            raise RuntimeError("SHORT_UPLOAD err at 0x%08X (resp=0x%02X)" % (address, resp[0]))
        return resp[1:1 + size]

    def write_u32(self, address, value):
        """SET_MTA + DOWNLOAD of one 32-bit value (little endian)."""
        self._cmd_checked("SET_MTA", bytes([0xF6, 0, 0, 0]) + struct.pack("<I", address & 0xFFFFFFFF))
        self._cmd_checked("DOWNLOAD", bytes([0xF0, 4]) + struct.pack("<I", value & 0xFFFFFFFF))

    def _cmd_checked(self, name, packet):
        resp = self._command(packet)
        if resp[0] != PID_RES:
            err = resp[1] if len(resp) > 1 else 0
            raise RuntimeError("%s rejected (resp=0x%02X err=0x%02X)" % (name, resp[0], err))
        return resp

    def daq_timestamp_tick_s(self):
        """Duration of one DAQ timestamp tick in seconds, from
        GET_DAQ_RESOLUTION_INFO: unit = bits 4-7 of the timestamp mode (0 =
        1 ns ... 9 = 1 s, 10-12 = 1-100 ps), times the ticks per unit."""
        resp = self._cmd_checked("GET_DAQ_RESOLUTION_INFO", bytes([0xD9]))
        mode = resp[5]
        ticks = struct.unpack_from("<H", resp, 6)[0]
        unit = mode >> 4
        if (mode & 0x07) != 4:
            raise RuntimeError("DAQ timestamps are not 32-bit (mode 0x%02X)" % mode)
        return ticks * 10.0 ** (unit - 9 if unit <= 9 else unit - 22)

    def daq_setup_single(self, address, size, ext=0, event=0):
        """Dynamic DAQ: 1 list / 1 ODT / 1 entry on `event`, timestamped.
        Returns the FIRST_PID of the DAQ list (DTO identification byte)."""
        self._cmd_checked("FREE_DAQ", bytes([0xD6]))
        self._cmd_checked("ALLOC_DAQ", bytes([0xD5, 0x00]) + struct.pack("<H", 1))
        self._cmd_checked("ALLOC_ODT", bytes([0xD4, 0x00]) + struct.pack("<H", 0) + bytes([1]))
        self._cmd_checked("ALLOC_ODT_ENTRY",
                          bytes([0xD3, 0x00]) + struct.pack("<H", 0) + bytes([0, 1]))
        self._cmd_checked("SET_DAQ_PTR",
                          bytes([0xE2, 0x00]) + struct.pack("<H", 0) + bytes([0, 0]))
        self._cmd_checked("WRITE_DAQ",
                          bytes([0xE1, 0xFF, size & 0xFF, ext & 0xFF]) +
                          struct.pack("<I", address & 0xFFFFFFFF))
        # mode 0x10 = TIMESTAMP; daq 0; event; prescaler 1; priority 0
        self._cmd_checked("SET_DAQ_LIST_MODE",
                          bytes([0xE0, 0x10]) + struct.pack("<HH", 0, event) + bytes([1, 0]))
        resp = self._cmd_checked("START_STOP_DAQ_LIST(select)",
                                 bytes([0xDE, 0x02]) + struct.pack("<H", 0))
        first_pid = resp[1] if len(resp) > 1 else 0
        self._cmd_checked("START_STOP_SYNCH(start)", bytes([0xDD, 0x01]))
        return first_pid

    def daq_setup_stress(self, base, odts, event=0, prescaler=1):
        """Dynamic DAQ for throughput stress: 1 list with len(odts) ODTs;
        odts[i] is the list of entry sizes of ODT i (stress_geometry). The
        entries read `base` + running offset. Timestamped.
        Returns the FIRST_PID of the DAQ list."""
        n_odts = len(odts)
        self._cmd_checked("FREE_DAQ", bytes([0xD6]))
        self._cmd_checked("ALLOC_DAQ", bytes([0xD5, 0x00]) + struct.pack("<H", 1))
        self._cmd_checked("ALLOC_ODT",
                          bytes([0xD4, 0x00]) + struct.pack("<H", 0) + bytes([n_odts]))
        for odt, entries in enumerate(odts):
            self._cmd_checked("ALLOC_ODT_ENTRY",
                              bytes([0xD3, 0x00]) + struct.pack("<H", 0) +
                              bytes([odt, len(entries)]))
        off = 0
        for odt, entries in enumerate(odts):
            self._cmd_checked("SET_DAQ_PTR",
                              bytes([0xE2, 0x00]) + struct.pack("<H", 0) + bytes([odt, 0]))
            for size in entries:  # WRITE_DAQ advances the entry pointer
                self._cmd_checked("WRITE_DAQ",
                                  bytes([0xE1, 0xFF, size & 0xFF, 0x00]) +
                                  struct.pack("<I", (base + off) & 0xFFFFFFFF))
                off += size
        # mode 0x10 = TIMESTAMP; daq 0; event; prescaler; priority 0
        self._cmd_checked("SET_DAQ_LIST_MODE",
                          bytes([0xE0, 0x10]) + struct.pack("<HH", 0, event) +
                          bytes([prescaler & 0xFF, 0]))
        resp = self._cmd_checked("START_STOP_DAQ_LIST(select)",
                                 bytes([0xDE, 0x02]) + struct.pack("<H", 0))
        first_pid = resp[1] if len(resp) > 1 else 0
        self._cmd_checked("START_STOP_SYNCH(start)", bytes([0xDD, 0x01]))
        return first_pid

    def daq_stop(self):
        try:
            self._command(bytes([0xDD, 0x00]), retries=1)  # STOP all lists
        except TimeoutError:
            pass

    def drain(self, quiet_s=0.3, max_s=3.0):
        """Discard buffered/incoming datagrams until the line is quiet (used
        after daq_stop so command responses are not fished out of a backlog)."""
        old_to = self.sock.gettimeout()
        self.sock.settimeout(quiet_s)
        t_end = time.time() + max_s
        try:
            while time.time() < t_end:
                try:
                    data, _src = self.sock.recvfrom(4096)
                except socket.timeout:
                    break
                self._observe(data)
        finally:
            self.sock.settimeout(old_to)


def run_daq(xcp, item, seconds, event=0):
    """DAQ smoke test: stream one variable via a 1-list/1-ODT DAQ session."""
    label, a, fmt, size = item
    print("[i] DAQ target: %s @ 0x%08X (%d bytes), event %d (%s), %gs" %
          (label, a, size, event, R5_EVENT_NAMES.get(event, "?"), seconds))
    tick_s = xcp.daq_timestamp_tick_s()
    first_pid = xcp.daq_setup_single(a, size, event=event)
    print("[+] DAQ RUNNING (first_pid=0x%02X, timestamp tick %g s) -- collecting ...\n" %
          (first_pid, tick_s))
    n = 0
    shown = 0
    prev_ts = None
    span_ticks = 0  # unwrapped: the 32-bit timestamp wraps (every 42.9 s at 10 ns)
    t_end = time.time() + seconds
    try:
        while time.time() < t_end:
            try:
                data, _src = xcp.sock.recvfrom(4096)
            except socket.timeout:
                continue
            for pkt in iter_tl_frames(data):
                # DTO: [odt u8][fill u8][daq u16][ts u32 in ODT0][data]
                # (xcplite.c ODT_HEADER_SIZE 4, DAQ_HDR_ODT_FIL_DAQW)
                if pkt[0] != first_pid or len(pkt) < 8 + size:
                    continue
                ts = struct.unpack_from("<I", pkt, 4)[0]
                val = struct.unpack_from(fmt, pkt, 8)[0]
                if prev_ts is not None:
                    span_ticks += (ts - prev_ts) & 0xFFFFFFFF
                prev_ts = ts
                n += 1
                if shown < 10 or n % 5000 == 0:
                    print("    ts=%-12d  %s = %s" % (ts, label,
                          ("%.4f" % val) if fmt in ("<f", "<d") else str(val)))
                    shown += 1
    finally:
        xcp.daq_stop()
    if n == 0:
        print("\n[x] no DTOs received -- DAQ path broken (check ctr/framing/event)")
        return 1
    span_s = max(span_ticks, 1) * tick_s
    print("\n[+] DAQ OK: %d samples in %.2fs of target time (~%.0f Hz)" %
          (n, span_s, (n - 1) / span_s if n > 1 else 0.0))
    return 0


# R5 diagnostic counters sampled before/after a stress run (all u32; resolved
# from Baremetal.elf). The A53 gateway counters are read through their OCM
# mirror (A53_DIAG_COUNTERS below).
R5_DIAG_COUNTERS = [
    "uz_xcp_control_cycle_count", "uz_xcp_transport_dto_lost_count", "uz_xcp_transport_response_count",
    "uz_xcp_transport_response_lost_count", "uz_xcp_transport_command_count", "uz_xcp_transport_command_wait_count",
    "uz_xcp_transport_command_oversize_count", "uz_xcp_transport_command_corrupt_count", "uz_xcp_transport_daq_notify_count",
    "uz_xcp_transport_response_notify_count", "uz_xcp_daq_refused_count",
]
R5_DIAG_ALARMS = ("uz_xcp_transport_response_lost_count", "uz_xcp_transport_dto_lost_count", "uz_xcp_transport_command_corrupt_count")


# A53 gateway counters, mirrored every IPI to fixed OCM addresses
# (shared/uz_xcp_ocm.h enum uz_xcp_gateway_diag_slot_t; keep in sync).
# Readable through the R5 engine by absolute address, no ELF needed.
A53_DIAG_ADDR = 0xFFFFC008
A53_DIAG_COUNTERS = [
    "uz_xcp_gateway_ring_resync_count", "uz_xcp_gateway_daq_level_max_bytes", "uz_xcp_gateway_command_dropped_count",
    "uz_xcp_gateway_drain_capped_count", "uz_xcp_gateway_daq_queue_dropped_count", "uz_xcp_gateway_response_queue_dropped_count",
    "uz_xcp_gateway_command_count", "uz_xcp_gateway_dto_count", "uz_xcp_gateway_tx_malformed_count",
    "uz_xcp_gateway_rx_malformed_count", "uz_xcp_gateway_sendto_error_count", "uz_xcp_gateway_sendto_dropped_count",
    "uz_xcp_gateway_ipi_count", "uz_xcp_gateway_daq_queue_level", "uz_xcp_gateway_master_lost_count",
    # A53 time profile (gateway UZ_XCP_GATEWAY_PROFILE): microsecond sums and counts,
    # evaluated by print_a53_prof() instead of being listed as counters.
    "uz_xcp_gateway_profile_now_us", "uz_xcp_gateway_profile_idle_us", "uz_xcp_gateway_profile_ipi_us",
    "uz_xcp_gateway_profile_ipi_max_us", "uz_xcp_gateway_profile_drain_us", "uz_xcp_gateway_profile_enqueue_us",
    "uz_xcp_gateway_profile_segments", "uz_xcp_gateway_profile_tx_us", "uz_xcp_gateway_profile_sendto_us",
    "uz_xcp_gateway_profile_sendto_calls", "uz_xcp_gateway_profile_tx_kib", "uz_xcp_gateway_profile_sendto_max_us",
    # counters appended after the profile (the enum is append only)
    "uz_xcp_gateway_daq_queue_dropped_dto_count",
]
A53_DIAG_GAUGES = ("uz_xcp_gateway_daq_queue_level", "uz_xcp_gateway_daq_level_max_bytes")  # levels: print the value, not a delta
A53_DIAG_ALARMS = ("uz_xcp_gateway_daq_queue_dropped_count", "uz_xcp_gateway_daq_queue_dropped_dto_count",
                   "uz_xcp_gateway_response_queue_dropped_count", "uz_xcp_gateway_tx_malformed_count",
                   "uz_xcp_gateway_rx_malformed_count", "uz_xcp_gateway_sendto_dropped_count", "uz_xcp_gateway_ring_resync_count",
                   "uz_xcp_gateway_command_dropped_count")
# OCM DAQ ring size (UZ_XCP_OCM_DAQ_RECORDS_BYTES), for uz_xcp_gateway_daq_level_max_bytes.
DAQ_RING_BYTES = 0x1C000

# Messages lost in the ECU before the A53 stamps the transport counter. The
# next message reports them in its counter field and the A53 advances the
# counter by them (UZ_XCP_CTR_SKIP_MAX), so every one is also a counter gap on
# the wire. A stress run fails with exit 3 if one of these moved, and with
# exit 4 if they could not be read. (core, counter, what was lost)
ECU_LOSS = (
    ("r5", "uz_xcp_transport_dto_lost_count", "DTOs lost in the full OCM DAQ ring (R5)"),
    ("a53", "uz_xcp_gateway_daq_queue_dropped_dto_count", "DTOs dropped with segments by the full A53 DAQ queue"),
    ("a53", "uz_xcp_gateway_response_queue_dropped_count", "responses dropped by the full A53 response queue"),
)


def read_a53_diag(xcp):
    """Read the mirrored A53 gateway counters (one SHORT_UPLOAD). Returns
    {name: value}, or {} if the read failed."""
    n = len(A53_DIAG_COUNTERS)
    try:
        raw = xcp.short_upload(A53_DIAG_ADDR, 4 * n)
    except (TimeoutError, RuntimeError):
        return {}
    return dict(zip(A53_DIAG_COUNTERS, struct.unpack("<%dI" % n, raw)))


def print_a53_prof(pre, post):
    """Where the A53 spends its time (gateway UZ_XCP_GATEWAY_PROFILE): the idle probe
    gives the free CPU; IPI hook, tx task and lwip_sendto are wall times
    (they include interrupts that hit them)."""
    if not pre or not post:
        return

    def d(name):
        return (post[name] - pre[name]) & 0xFFFFFFFF

    win = d("uz_xcp_gateway_profile_now_us")
    if win == 0:
        print("    A53 gateway profile: no data (gateway built without UZ_XCP_GATEWAY_PROFILE?)")
        return

    def pct(us):
        return 100.0 * us / win

    ipis = d("uz_xcp_gateway_ipi_count")
    rec = d("uz_xcp_gateway_profile_segments")
    sends = d("uz_xcp_gateway_profile_sendto_calls")
    idle, ipi, tx, snd = (d("uz_xcp_gateway_profile_idle_us"), d("uz_xcp_gateway_profile_ipi_us"),
                          d("uz_xcp_gateway_profile_tx_us"), d("uz_xcp_gateway_profile_sendto_us"))
    print("    A53 gateway profile while DAQ ran (%.1f s):" % (win / 1e6))
    print("      A53 time split         idle %5.1f %%   IPI hook %5.1f %%   tx task %5.1f %%"
          "   other (lwIP RX, GEM IRQs, other tasks) %5.1f %%"
          % (pct(idle), pct(ipi), pct(tx), 100.0 - pct(idle) - pct(ipi) - pct(tx)))
    if ipis:
        print("      IPI hook               %d/s, avg %5.1f us, max %5.1f us (last full second)"
              % (ipis / (win / 1e6), ipi / ipis, post["uz_xcp_gateway_profile_ipi_max_us"]))
    if rec:
        print("      per DAQ segment        copy out of OCM %5.2f us, into the queue %5.2f us"
              "   (%.1f segments per IPI)"
              % (d("uz_xcp_gateway_profile_drain_us") / rec, d("uz_xcp_gateway_profile_enqueue_us") / rec,
                 rec / ipis if ipis else 0.0))
    if sends:
        kb = d("uz_xcp_gateway_profile_tx_kib")
        print("      datagrams              %d/s, avg %4.0f B; lwip_sendto avg %5.1f us, max %6.1f us;"
              " tx task per datagram %5.1f us"
              % (sends / (win / 1e6), 1024.0 * kb / sends, snd / sends,
                 post["uz_xcp_gateway_profile_sendto_max_us"], tx / sends))


def read_r5_diag(xcp, addrs):
    """Read the resolved diagnostic counters. Returns {name: value}."""
    out = {}
    for name in R5_DIAG_COUNTERS:
        if name in addrs:
            try:
                out[name] = struct.unpack("<I", xcp.short_upload(addrs[name], 4))[0]
            except (TimeoutError, RuntimeError):
                pass
    return out


# Largest single ODT entry the R5 engine accepts (XCP_MAX_ODT_ENTRY_SIZE in
# xcplib_r5_cfg.h, GET_DAQ_RESOLUTION_INFO MAX_ODT_ENTRY_SIZE_DAQ). WRITE_DAQ
# with a bigger entry is refused with ERR_OUT_OF_RANGE (0x22).
MAX_ODT_ENTRY_SIZE = 240


def stress_geometry(target_bytes, max_dto):
    """Layout of a stress list: one list of entry sizes per ODT. XCPlite DTO
    overhead per ODT: 4-byte header ([odt][fill][daq u16]) + 4-byte timestamp
    in ODT0 only (xcplite.c: max payload = MAX_DTO - 4 - (odt==0 ? 4 : 0)).
    Each entry is at most MAX_ODT_ENTRY_SIZE, and an ODT is filled with as
    many entries as fit. That gives the fewest ODTs for the slave's MAX_DTO,
    like CANape does, and the ODT count is what costs ISR time on the R5
    (one DAQ message per ODT and cycle)."""
    odts = []
    remaining = target_bytes
    while remaining > 0 and len(odts) < 200:
        budget = (max_dto - 4 - (4 if not odts else 0)) & ~3
        entries = []
        while remaining > 0 and budget > 0 and len(entries) < 255:
            size = min(remaining, budget, MAX_ODT_ENTRY_SIZE)
            entries.append(size)
            remaining -= size
            budget -= size
        odts.append(entries)
    return odts


# R5 transport profile (uz_xcp_profile, uz/uz_xcp/uz_xcp_profile.h, UZ_XCP_PROFILE). Layout
# version 3 (OCM rings): 8 x u32, 7 x u64 = 88 bytes. Keep in sync with uz_xcp_profile.h.
PROF_FMT = "<8I7Q"
PROF_FIELDS = ("version cpu_frequency_Hz reset daq_cycle_count daq_cycle_cpu_cycles_max publish_cpu_cycles_max "
               "daq_notification_count command_count elapsed_cpu_cycles daq_cycle_cpu_cycles sample_cpu_cycles "
               "publish_cpu_cycles daq_bytes isr_time_ns command_cpu_cycles").split()


def prof_reset(xcp, addr):
    """Ask the R5 to restart its profile (field `reset`, offset 8). SET_MTA +
    DOWNLOAD; the next control cycle clears the sums."""
    xcp._cmd_checked("SET_MTA", bytes([0xF6, 0, 0, 0]) + struct.pack("<I", addr + 8))
    xcp._cmd_checked("DOWNLOAD", bytes([0xF0, 4]) + struct.pack("<I", 1))


def prof_read(xcp, addr):
    raw = xcp.short_upload(addr, struct.calcsize(PROF_FMT))
    if struct.unpack_from("<I", raw)[0] != 3:
        return None  # another transport generation: no profile
    return dict(zip(PROF_FIELDS, struct.unpack(PROF_FMT, raw)))


def print_prof(p):
    """Where the R5 spends its XCP time: the XCP part of the control ISR
    (sampling into the DAQ ring, publishing), the ISR in total, and the
    command execution in the main loop."""
    hz = float(p["cpu_frequency_Hz"])
    calls = p["daq_cycle_count"]
    if not calls or not hz or not p["elapsed_cpu_cycles"]:
        print("    R5 transport profile: no data")
        return

    def us(cyc):
        return 1e6 * cyc / hz

    elapsed = us(p["elapsed_cpu_cycles"])
    isr = p["isr_time_ns"] / 1000.0
    print("    R5 transport profile while DAQ ran (%.1f s, %d control cycles):" % (elapsed / 1e6, calls))
    print("      per control cycle      ISR %5.2f us; uz_xcp DAQ   avg %5.2f us, max %5.2f us"
          % (isr / calls, us(p["daq_cycle_cpu_cycles"]) / calls, us(p["daq_cycle_cpu_cycles_max"])))
    print("        of it                sampling into the ring %5.2f us, publish %5.2f us (max %5.2f us)"
          % (us(p["sample_cpu_cycles"]) / calls, us(p["publish_cpu_cycles"]) / calls, us(p["publish_cpu_cycles_max"])))
    kb = p["daq_bytes"] / 1024.0
    if kb > 0:
        print("      DAQ ring               %.1f MB = %.1f MB/s; publish %5.2f us/KB; sampling %5.2f us/KB"
              % (p["daq_bytes"] / 1e6, p["daq_bytes"] / elapsed, us(p["publish_cpu_cycles"]) / kb,
                 us(p["sample_cpu_cycles"]) / kb))
    print("      IPIs from the ISR      %d = %.0f/s"
          % (p["daq_notification_count"], p["daq_notification_count"] / (elapsed / 1e6)))
    print("      R5 time split          control ISR %5.1f %%   commands %5.1f %% (%d commands)"
          % (100.0 * isr / elapsed, 100.0 * us(p["command_cpu_cycles"]) / elapsed, p["command_count"]))


class CtrCheck:
    """Exact check of the XCP transport counter of the received frames.

    The A53 stamps the counter on every frame when it sends the datagram, one
    step per frame, so a clean path delivers every value exactly once and in
    order. The check keeps the last WINDOW values: a value that leaves the
    window without having arrived is missing, one that arrives a second time
    is a duplicate, one that arrives behind a later value is late.

    Duplicates must not be offset against gaps: a datagram sent with the
    contents of a later one (the A53 transmit buffer reused before the DMA
    read it, fixed 2026-11-23) shows up as a gap followed by a backward step,
    and counting the backward frames as "late, not lost" hid the loss.
    A 16-bit counter cannot place a value more than half its range away, so
    the window is 2^15 values.
    """
    WINDOW = 1 << 15

    def __init__(self):
        self._mask = self.WINDOW - 1
        # 1 = arrived; the slots start as "arrived" because the values before
        # the first frame are not expected.
        self._seen = bytearray(b"\x01") * self.WINDOW
        self.hi = None     # newest counter value, unwrapped
        self.lost = 0      # left the window without arriving
        self.dup = 0       # arrived a second time
        self.late = 0      # arrived after a later value
        self.too_old = 0   # further back than the window: late or duplicate

    def add(self, ctr):
        hi = self.hi
        if hi is None:
            self.hi = ctr
            return
        seen = self._seen
        mask = self._mask
        d = (ctr - hi) & 0xFFFF
        if d == 1:  # the normal case
            i = (hi + 1) & mask
            if not seen[i]:
                self.lost += 1  # value hi + 1 - WINDOW never arrived
            seen[i] = 1
            self.hi = hi + 1
        elif d and d < 0x8000:  # forward with d - 1 values skipped
            for s in range(hi + 1, hi + d + 1):
                i = s & mask
                if not seen[i]:
                    self.lost += 1
                seen[i] = 0
            seen[(hi + d) & mask] = 1
            self.hi = hi + d
        else:  # the newest value again, or backwards
            back = (hi - ctr) & 0xFFFF
            if back >= self.WINDOW:
                self.too_old += 1
                return
            i = (hi - back) & mask
            if seen[i]:
                self.dup += 1
            else:
                seen[i] = 1
                self.late += 1

    def missing(self):
        """Values that have not arrived: lost for good plus those still open
        in the window (counted as lost at the end of a run)."""
        return self.lost + self._seen.count(0)


def run_stress(xcp, args, max_dto):
    """DAQ throughput stress: one wide multi-ODT list on args.daq_event (by
    default the full control rate). Verifies the CP7 gateway path under load: UDP batching
    (frames/datagram), the transport CTR of every frame (CtrCheck), and the
    R5/A53 drop counters. Messages lost before the A53 stamps the CTR
    (ECU_LOSS) are reported as counter gaps as well, so the gaps must equal
    those counters plus what was lost at or after sendto."""
    odts = stress_geometry(args.stress_bytes, max_dto)
    per_cycle = sum(sum(entries) for entries in odts)
    # The OCM DAQ ring holds 112 KB: what the A53 does not take in time is
    # refused at the source and counted in uz_xcp_transport_dto_lost_count.
    print("[i] stress: %d B/cycle in %d ODTs (MAX_DTO %d) @ base 0x%08X, event %d (%s), %gs" %
          (per_cycle, len(odts), max_dto, args.stress_base, args.daq_event,
           R5_EVENT_NAMES.get(args.daq_event, "?"), args.daq_seconds))
    print("[i]         (at 10 kHz control rate = %.0f Mbit/s DAQ payload)" %
          (per_cycle * 10e3 * 8 / 1e6))
    # What the R5 DAQ budget counts (uz_xcp_check_daq_start): per DTO the
    # 4-byte TL header, the 4-byte ODT header, the timestamp in the first ODT
    # and the entries, aligned to 4.
    budget_bytes = sum(4 + ((sum(e) + 4 + (4 if i == 0 else 0) + 3) & ~3) for i, e in enumerate(odts))
    print("[i]         %d transport bytes per cycle for the R5 DAQ budget" % budget_bytes)

    diag_addrs = nm_lookup(DEFAULT_ELF_R5, args.nm, R5_DIAG_COUNTERS)
    pre = read_r5_diag(xcp, diag_addrs)
    if not pre:
        print("[!] R5 diag counters not resolvable (no Baremetal.elf?) -- skipping deltas")
    pre_a53 = read_a53_diag(xcp)
    prof_addr = nm_lookup(DEFAULT_ELF_R5, args.nm, ["uz_xcp_profile"]).get("uz_xcp_profile")
    prof = None
    if prof_addr is not None:
        try:
            prof_reset(xcp, prof_addr)
        except (TimeoutError, RuntimeError) as e:
            print("[!] R5 transport profile not resettable (%s) -- skipping it" % e)
            prof_addr = None

    # A large kernel receive buffer so the flood is not dropped PC-side: at
    # 160 Mbit/s a ~100 ms Windows scheduling hiccup already costs 2 MB.
    try:
        xcp.sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 32 * 1024 * 1024)
    except OSError:
        pass
    try:
        print("[i] socket receive buffer: %.1f MB" %
              (xcp.sock.getsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF) / 1e6))
    except OSError:
        pass

    budget_addr = budget_old = None
    if args.daq_budget is not None:
        budget_addr = nm_lookup(DEFAULT_ELF_R5, args.nm, ["uz_xcp_daq_budget_bytes"]).get("uz_xcp_daq_budget_bytes")
        if budget_addr is None:
            print("[x] uz_xcp_daq_budget_bytes not in the ELF, --daq-budget not possible")
            return 4
        budget_old = struct.unpack("<I", xcp.short_upload(budget_addr, 4))[0]
        xcp.write_u32(budget_addr, args.daq_budget)
        print("[i] R5 DAQ budget raised for this run: %d -> %d bytes per control cycle" % (budget_old, args.daq_budget))
    try:
        return _run_stress_daq(xcp, args, odts, diag_addrs, pre, pre_a53, prof_addr)
    finally:
        if budget_addr is not None:
            xcp.write_u32(budget_addr, budget_old)


def _run_stress_daq(xcp, args, odts, diag_addrs, pre, pre_a53, prof_addr):
    prof = None
    tick_s = xcp.daq_timestamp_tick_s()
    try:
        first_pid = xcp.daq_setup_stress(args.stress_base, odts,
                                         event=args.daq_event,
                                         prescaler=args.prescaler)
    except RuntimeError as e:
        if "START_STOP_SYNCH(start)" not in str(e) or "err=0x2A" not in str(e):
            raise
        # ERR_DAQ_CONFIG at start: the R5 DAQ budget refused the setup.
        names = ["uz_xcp_daq_budget_bytes", "uz_xcp_daq_requested_bytes"]
        vals = {}
        for name, addr in nm_lookup(DEFAULT_ELF_R5, args.nm, names).items():
            try:
                vals[name] = struct.unpack("<I", xcp.short_upload(addr, 4))[0]
            except (TimeoutError, RuntimeError):
                pass
        print("\n[x] DAQ start refused (ERR_DAQ_CONFIG) by the R5 DAQ budget: %s B per control "
              "cycle requested (uz_xcp_daq_requested_bytes), %s B allowed (uz_xcp_daq_budget_bytes)" %
              (vals.get("uz_xcp_daq_requested_bytes", "?"), vals.get("uz_xcp_daq_budget_bytes", "?")))
        return 5
    print("[+] DAQ RUNNING (first_pid=0x%02X, %d ODTs, timestamp tick %g s) -- collecting ...\n" %
          (first_pid, len(odts), tick_s))

    buf = bytearray(4096)
    dgrams = frames = payload = cycles = 0
    ctr_check = CtrCheck()
    prev_ts = None
    span_ticks = 0  # unwrapped: the 32-bit timestamp wraps (every 42.9 s at 10 ns)
    t0 = time.monotonic()
    t_end = t0 + args.daq_seconds
    t_tick = t0 + 1.0
    tick_payload = tick_dgrams = 0
    xcp.sock.settimeout(0.5)
    try:
        while True:
            now = time.monotonic()
            if now >= t_end:
                break
            if now >= t_tick:
                print("    %5.1fs  %6d dgrams/s  %7.2f Mbit/s payload  ctr missing=%d dup=%d" %
                      (now - t0, dgrams - tick_dgrams,
                       (payload - tick_payload) * 8 / 1e6,
                       ctr_check.missing(), ctr_check.dup))
                t_tick += 1.0
                tick_payload, tick_dgrams = payload, dgrams
            try:
                n = xcp.sock.recv_into(buf)
            except socket.timeout:
                continue
            dgrams += 1
            off = 0
            while off + 4 <= n:
                dlc, ctr = struct.unpack_from("<HH", buf, off)
                if dlc == 0 or off + 4 + dlc > n:
                    break  # padding / malformed tail
                frames += 1
                payload += dlc
                ctr_check.add(ctr)
                # ODT0 DTO: [odt u8][fill u8][daq u16][ts u32][data]
                if buf[off + 4] == first_pid and dlc >= 8:
                    ts = struct.unpack_from("<I", buf, off + 8)[0]
                    if prev_ts is not None:
                        span_ticks += (ts - prev_ts) & 0xFFFFFFFF
                    prev_ts = ts
                    cycles += 1
                off += 4 + dlc
    finally:
        # From here on, frames arrive in the command and drain paths: the
        # observer keeps the CtrCheck complete (losses at the end of the
        # measurement are reported in the stop response or a later one).
        xcp.frame_observer = ctr_check.add
        if prof_addr is not None:
            try:  # while DAQ still runs
                prof = prof_read(xcp, prof_addr)
            except (TimeoutError, RuntimeError):
                prof = None
        a53_prof_post = read_a53_diag(xcp)  # same window as the R5 profile
        xcp.daq_stop()
        xcp.drain()

    wall_s = max(time.monotonic() - t0, 1e-6)
    post = read_r5_diag(xcp, diag_addrs)
    post_a53 = read_a53_diag(xcp)
    xcp.frame_observer = None

    print("\n[+] stress summary (%.2fs wall):" % wall_s)
    print("    datagrams        %10d   (%.0f/s, %.1f frames/datagram)" %
          (dgrams, dgrams / wall_s, frames / dgrams if dgrams else 0.0))
    print("    TL frames        %10d   (%.0f/s)" % (frames, frames / wall_s))
    print("    DAQ payload      %10d B (%.2f Mbit/s; wire ~%.2f Mbit/s)" %
          (payload, payload * 8 / wall_s / 1e6,
           (payload + 4 * frames + 42 * dgrams) * 8 / wall_s / 1e6))
    if cycles > 1:
        span_s = max(span_ticks, 1) * tick_s
        print("    event cycles     %10d   (~%.0f Hz of target time)" %
              (cycles, (cycles - 1) / span_s))
    missing = ctr_check.missing()
    print("    ctr missing      %10d frames (%.5f%%)%s" %
          (missing, 100.0 * missing / frames if frames else 0.0,
           "  <-- counter gaps, compared with the ECU loss counters below" if missing else ""))
    print("    ctr duplicated   %10d frames%s" %
          (ctr_check.dup, "  <-- sent twice: the A53 transmit path" if ctr_check.dup else ""))
    if ctr_check.late:
        print("    ctr late        %10d frames (arrived after a later one; CANape counts "
              "these as counter errors too)" % ctr_check.late)
    if ctr_check.too_old:
        print("    ctr too old      %10d frames (more than %d values back: late or "
              "duplicated)  <-- investigate" % (ctr_check.too_old, CtrCheck.WINDOW))
    if pre and post:
        print("    R5 counter deltas over the run:")
        for name in R5_DIAG_COUNTERS:
            if name in pre and name in post:
                d = (post[name] - pre[name]) & 0xFFFFFFFF
                flag = ""
                if d and name in R5_DIAG_ALARMS:
                    flag = "  <-- investigate"
                print("      %-24s +%d%s" % (name, d, flag))
    if pre_a53 and post_a53:
        print("    A53 gateway counter deltas over the run (OCM mirror):")
        for name in A53_DIAG_COUNTERS:
            if name.startswith("uz_xcp_gateway_profile_"):
                continue  # time profile: see print_a53_prof
            if name in pre_a53 and name in post_a53:
                if name in A53_DIAG_GAUGES:
                    extra = (" (%.1f %% of the DAQ ring)" % (100.0 * post_a53[name] / DAQ_RING_BYTES)
                             if name == "uz_xcp_gateway_daq_level_max_bytes" else " (level now)")
                    print("      %-26s  %d%s" % (name, post_a53[name], extra))
                    continue
                d = (post_a53[name] - pre_a53[name]) & 0xFFFFFFFF
                flag = ""
                if d and name in A53_DIAG_ALARMS:
                    flag = "  <-- investigate"
                print("      %-26s +%d%s" % (name, d, flag))
        print("    (on missing frames: uz_xcp_gateway_sendto_dropped_count > 0 = ECU dropped it after retries, "
              "0 = wire/PC-side loss)")
    else:
        print("    (A53 gateway counters not readable)")
    if prof:
        print_prof(prof)
    print_a53_prof(pre_a53, a53_prof_post)
    ecu_lines, unread = [], []
    ecu_lost = 0
    for core, name, what in ECU_LOSS:
        a, b = (pre, post) if core == "r5" else (pre_a53, post_a53)
        if a and b and name in a and name in b:
            d = (b[name] - a[name]) & 0xFFFFFFFF
            if d:
                ecu_lines.append("%d %s (%s)" % (d, what, name))
                ecu_lost += d
        else:
            unread.append(name)
    if ecu_lines:
        print("\n[x] lost in the ECU before the transport counter was stamped:")
        for line in ecu_lines:
            print("      " + line)
    if ecu_lost or missing:
        after = missing - ecu_lost
        print("    counter gaps %d = %d reported by the ECU %s %d lost at or after sendto (lwIP, wire, PC)%s" %
              (missing, ecu_lost, "+" if after >= 0 else "-", abs(after),
               "" if after >= 0 else "  <-- FEWER gaps than ECU losses: a loss was not reported"))
    if frames == 0:
        print("\n[x] no DTOs received -- stress FAILED")
        return 1
    if ctr_check.dup or ctr_check.too_old:
        print("\n[+] stress completed WITH DUPLICATED FRAMES -- see counters")
        return 2
    if ecu_lost:
        print("\n[x] stress FAILED: ECU-side DAQ loss (see above)")
        return 3
    if missing:
        print("\n[+] stress completed WITH MISSING FRAMES -- see counters")
        return 2
    if unread:
        print("\n[x] stress FAILED (unverified): %s not readable, ECU-side loss unknown "
              "(a starved R5 main loop takes no commands)" % ", ".join(unread))
        return 4
    print("\n[+] stress PASSED (every counter value once%s, no ECU-side drops)" %
          (", %d late" % ctr_check.late if ctr_check.late else ", in order"))
    return 0


def main():
    ap = argparse.ArgumentParser(description="Poll the UltraZohm XCPlite slave over UDP (no CANape needed).")
    ap.add_argument("--ip", required=True, help="UltraZohm board IP address")
    ap.add_argument("--port", type=int, default=5556, help="XCP UDP port (default 5556)")
    ap.add_argument("--interval", type=float, default=0.2, help="poll period in seconds (default 0.2)")
    ap.add_argument("--elf", default=DEFAULT_ELF, help="ELF to resolve symbol names from "
                    "(default: the workspace Baremetal.elf, the Option Z R5 slave)")
    ap.add_argument("--nm", default=DEFAULT_NM, help="path to nm (default: the Vitis armr5 nm)")
    ap.add_argument("--watch", action="append", default=[], metavar="NAME|0xADDR[:TYPE]",
                    help="arbitrary read (repeatable). TYPE in u8/u16/u32/i32/f32/f64 "
                         "(default f32). NAME resolved from --elf, falling back to "
                         "Baremetal.elf (the Option Z R5 engine, arbitrary addressing).")
    ap.add_argument("--daq", action="store_true",
                    help="DAQ smoke test: stream the first --watch item (default "
                         "uz_xcp_control_cycle_count:u32) via a real DAQ list on --daq-event")
    ap.add_argument("--daq-seconds", type=float, default=None,
                    help="capture duration (default: 3s for --daq, 10s for --stress)")
    ap.add_argument("--daq-event", type=int, default=0, choices=sorted(R5_EVENT_NAMES),
                    help="DAQ event channel for --daq/--stress: "
                         + ", ".join("%d=%s" % (k, v) for k, v in sorted(R5_EVENT_NAMES.items()))
                         + " (default 0 = control-ISR rate)")
    ap.add_argument("--stress", action="store_true",
                    help="DAQ throughput stress: one wide multi-ODT list on --daq-event "
                         "(default the control rate). Reports Mbit/s, frames/datagram "
                         "(CP7 batching), transport-CTR gaps (= lost records) and "
                         "the R5/A53 counter deltas. Exit 0 = passed, 1 = no data, "
                         "2 = CTR gaps lost at or after sendto, or duplicates, 3 = loss in "
                         "the ECU before the CTR stamp (uz_xcp_transport_dto_lost_count, "
                         "uz_xcp_gateway_daq_queue_dropped_dto_count; reported as CTR gaps too), 4 = those "
                         "counters not readable, 5 = DAQ start refused by the R5 DAQ "
                         "budget (uz_xcp_daq_budget_bytes per control cycle).")
    ap.add_argument("--stress-bytes", type=int, default=2000,
                    help="target DAQ payload bytes per control cycle (default 2000 "
                         "= 160 Mbit/s at 10 kHz). The R5 DAQ budget refuses a start "
                         "above 1250 transport bytes per cycle at 40 kHz, 5000 at "
                         "10 kHz (exit 5)")
    ap.add_argument("--stress-base", type=lambda x: int(x, 0), default=0xFFFC1000,
                    help="measurement block base address (default 0xFFFC1000: OCM bank 0 "
                         "behind the boot handshakes, 60 KB, unused at run time, allow-listed)")
    ap.add_argument("--daq-budget", type=int, default=None,
                    help="raise the R5 DAQ budget (uz_xcp_daq_budget_bytes) to this many bytes "
                         "per control cycle for the --stress run and restore it afterwards; "
                         "for overload tests only")
    ap.add_argument("--prescaler", type=int, default=1,
                    help="DAQ event prescaler for --stress (default 1 = full rate)")
    args = ap.parse_args()
    if args.daq_seconds is None:
        args.daq_seconds = 10.0 if args.stress else 3.0

    print("[i] connecting to %s:%d ..." % (args.ip, args.port))

    xcp = XcpUdp(args.ip, args.port)
    try:
        info = xcp.connect()
        print("[+] CONNECTED  (MAX_CTO=%d  MAX_DTO=%d)" % (info["max_cto"], info["max_dto"]))

        if args.stress:
            return run_stress(xcp, args, info["max_dto"])

        if args.daq:
            specs = args.watch if args.watch else ["uz_xcp_control_cycle_count:u32"]
            items = parse_watch(specs, args.elf, args.nm)
            if not items:
                print("[x] cannot resolve a DAQ target (use --watch NAME:TYPE or 0xADDR:TYPE)")
                return 1
            return run_daq(xcp, items[0], args.daq_seconds, event=args.daq_event)

        if args.watch:
            # Arbitrary read (Option Z: any R5 address via the identity-mapped engine).
            items = parse_watch(args.watch, args.elf, args.nm)
            if not items:
                print("[x] no watch items resolved")
                return 1
            for (label, a, _fmt, _sz) in items:
                print("[i] %s @ 0x%08X" % (label, a))
            print("    arbitrary read -- Ctrl+C to stop\n")
            print("    " + "  ".join("%-16s" % i[0] for i in items))
            while True:
                vals = []
                for (label, a, fmt, size) in items:
                    v = struct.unpack(fmt, xcp.short_upload(a, size))[0]
                    vals.append(("%-16.4f" if fmt in ("<f", "<d") else "%-16d") % v)
                print("    " + "  ".join(vals))
                time.sleep(args.interval)

        # No mode flag: connectivity test only (already proved the full path:
        # UDP -> gateway -> OCM -> engine -> response). Next: --watch or --daq.
        print("[i] connect-only OK. Try:  --watch uz_xcp_control_cycle_count:u32   or  --daq")
    except KeyboardInterrupt:
        print("\n[i] stopping")
    except (TimeoutError, RuntimeError) as e:
        print("[x] %s" % e)
        return 1
    finally:
        xcp.disconnect()
        xcp.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
