#!/usr/bin/env python3
"""
xcp_functional_checks.py - functional checks of the XCP slave of the
UltraZohm (XCPlite engine on the R5, UDP gateway on the A53).

Purpose
-------
Checks with one command, without CANape, what the XCP pages of the docs
promise: which memory XCP may read and write, 8-byte writes, the limits of
the DAQ configuration, the DAQ budget, and that the session survives broken
datagrams and many connects (docs/source/guide/XCP/XCP_testing.rst,
"Functional checks"). Run it after a change to the memory access rules, the
DAQ configuration, the transport or the gateway.

Every write check writes back the bytes it has just read, so even a broken
write gate cannot change memory. Only the 8-byte write checks write test
patterns, over three counters of the R5 that change only on a refused write
or a DAQ start, and restore them afterwards.

Requirements
------------
- Python 3.7+, standard library only, and xcp_poll.py from this directory.
- Both apps built with UZ_LOGGING_PATH_XCP and flashed, and the R5 ELF of
  exactly that build (default vitis/workspace/Baremetal/Debug/Baremetal.elf,
  or --elf).
- No other XCP master connected (CANape, xcp_poll.py): the checks connect
  and disconnect many times, and the gateway follows the newest master.

Usage
-----
    python xcp_functional_checks.py --ip 192.168.1.233
    python xcp_functional_checks.py --ip 192.168.1.233 --read-only   # R5 built with UZ_XCP_READ_ONLY 1

Exit code: 0 all checks passed, 1 at least one check failed, 2 no connection
or the ELF does not belong to the firmware on the board.
"""

import argparse
import socket
import struct
import sys
import time

import xcp_poll as xp

# XCP error codes (ASAM MCD-1 XCP, part 2)
ERR_OUT_OF_RANGE = 0x22
ERR_WRITE_PROTECTED = 0x23
ERR_ACCESS_DENIED = 0x24
ERR_DAQ_CONFIG = 0x2A
ERR_MEMORY_OVERFLOW = 0x30
ERR_NAMES = {0x20: "ERR_CMD_UNKNOWN", 0x21: "ERR_CMD_SYNTAX", ERR_OUT_OF_RANGE: "ERR_OUT_OF_RANGE",
             ERR_WRITE_PROTECTED: "ERR_WRITE_PROTECTED", ERR_ACCESS_DENIED: "ERR_ACCESS_DENIED",
             0x29: "ERR_SEQUENCE", ERR_DAQ_CONFIG: "ERR_DAQ_CONFIG", ERR_MEMORY_OVERFLOW: "ERR_MEMORY_OVERFLOW"}

# Memory of the R5 as the gate in uz/uz_xcp/uz_xcp.c sees it
R5_DDR_END = 0x47FF0000      # UZ_XCP_DDR_END, end of the readable DDR of the R5
OCM_TEST_AREA = 0xFFFC1000   # free part of OCM bank 0: readable, written by nobody, used as DAQ load

# Largest ODT entry (XCP_MAX_ODT_ENTRY_SIZE in third_party/xcplite/xcplib_r5_cfg.h)
MAX_ODT_ENTRY_SIZE = xp.MAX_ODT_ENTRY_SIZE

# The budget check asks for 200 bytes more than the budget. A budget above
# this was raised by hand (xcp_poll.py --daq-budget), and the check is skipped
# instead of building a DAQ list close to the size of the DAQ tables.
MAX_BUDGET_CHECKED = 50000

RECONNECT_CYCLES = 30
RECONNECT_LOAD_BYTES = 1000  # DAQ load per control cycle in the reconnect cycles (if the budget allows)

SYMBOLS = ("uz_xcp_control_cycle_count", "uz_xcp_write_denied_count",
           "Global_Data", "uz_xcp_process_commands", "slices", "_heap_start", "_stack_end",
           "uz_xcp_daq_budget_bytes", "uz_xcp_daq_requested_bytes", "uz_xcp_daq_refused_count",
           "uz_xcp_transport_response_lost_count", "uz_xcp_transport_dto_lost_count",
           "uz_xcp_transport_command_corrupt_count")
R5_LOSS_COUNTERS = ("uz_xcp_transport_response_lost_count", "uz_xcp_transport_dto_lost_count",
                    "uz_xcp_transport_command_corrupt_count")
# Alarm counters of the A53 gateway that no check may move (the malformed
# datagram check moves uz_xcp_gateway_rx_malformed_count on purpose).
A53_LOSS_COUNTERS = tuple(n for n in xp.A53_DIAG_ALARMS if n != "uz_xcp_gateway_rx_malformed_count")


class Checks:
    """Collects the results and prints one line per check."""

    def __init__(self):
        self.results = []

    def check(self, name, ok, detail=""):
        self.results.append((name, bool(ok)))
        print("  [%s] %s%s" % ("PASS" if ok else "FAIL", name, (": " + detail) if detail else ""))
        return ok

    @staticmethod
    def skip(name, reason):
        print("  [SKIP] %s: %s" % (name, reason))

    def passed(self):
        return sum(1 for _, ok in self.results if ok)


def err_name(err):
    if err is None:
        return "no error code"
    return ERR_NAMES.get(err, "error 0x%02X" % err)


def command(x, packet):
    """Send one command. Returns (True, None) on a positive response, else (False, error code)."""
    r = x._command(packet)
    if r[0] == xp.PID_RES:
        return True, None
    return False, (r[1] if len(r) > 1 else None)


def read_u32(x, address):
    return struct.unpack("<I", x.short_upload(address, 4))[0]


def upload(x, address, size):
    """SHORT_UPLOAD that reports a refusal instead of raising it."""
    return command(x, bytes([0xF4, size, 0, 0]) + struct.pack("<I", address))


def download(x, address, data):
    """SET_MTA + DOWNLOAD. Returns (accepted, error code)."""
    ok, err = command(x, bytes([0xF6, 0, 0, 0]) + struct.pack("<I", address))
    if not ok:
        return False, err
    return command(x, bytes([0xF0, len(data)]) + data)


def write_back(x, address, size=4):
    """Read `size` bytes and write the same bytes back: tests the gate without changing memory."""
    return download(x, address, x.short_upload(address, size))


def setup_daq(x, base, odts, event=0):
    """One DAQ list with len(odts) ODTs; odts[i] are the entry sizes of ODT i
    (xcp_poll.stress_geometry), reading from `base` onwards. Starts the list.
    Returns (None, None) when it runs, else (command, error code) of the
    first refused command."""
    steps = [("FREE_DAQ", bytes([0xD6])),
             ("ALLOC_DAQ", bytes([0xD5, 0]) + struct.pack("<H", 1)),
             ("ALLOC_ODT", bytes([0xD4, 0]) + struct.pack("<HB", 0, len(odts)))]
    for odt, entries in enumerate(odts):
        steps.append(("ALLOC_ODT_ENTRY", bytes([0xD3, 0]) + struct.pack("<HBB", 0, odt, len(entries))))
    offset = 0
    for odt, entries in enumerate(odts):
        steps.append(("SET_DAQ_PTR", bytes([0xE2, 0]) + struct.pack("<HBB", 0, odt, 0)))
        for size in entries:
            steps.append(("WRITE_DAQ", bytes([0xE1, 0xFF, size, 0]) + struct.pack("<I", base + offset)))
            offset += size
    steps += [("SET_DAQ_LIST_MODE", bytes([0xE0, 0x10]) + struct.pack("<HHBB", 0, event, 1, 0)),
              ("START_STOP_DAQ_LIST", bytes([0xDE, 0x02]) + struct.pack("<H", 0)),
              ("START_STOP_SYNCH", bytes([0xDD, 0x01]))]
    for name, packet in steps:
        ok, err = command(x, packet)
        if not ok:
            return name, err
    return None, None


def check_writes(c, x, sym, read_only):
    print("== Writes")
    denied_before = read_u32(x, sym["uz_xcp_write_denied_count"])
    refused = 0
    for label, address in ((".bss (uz_xcp_daq_refused_count)", sym["uz_xcp_daq_refused_count"]),
                           (".data (Global_Data)", sym["Global_Data"])):
        ok, err = write_back(x, address)
        if read_only:
            c.check("write refused (read-only build): " + label, (not ok) and err == ERR_WRITE_PROTECTED,
                    "accepted" if ok else err_name(err))
            refused += 1
        else:
            c.check("write accepted: " + label, ok, "" if ok else err_name(err))
    for label, address in ((".text (uz_xcp_process_commands)", sym["uz_xcp_process_commands"]),
                           (".rodata (slices)", sym["slices"]),
                           ("heap (_heap_start)", sym["_heap_start"]),
                           ("stack (_stack_end)", sym["_stack_end"]),
                           ("ATCM, exception vectors (0x40)", 0x40),
                           ("BTCM (0x20000)", 0x20000),
                           ("OCM start-up handshakes (0xFFFC0000)", 0xFFFC0000),
                           ("OCM DAQ ring (0xFFFE0000)", 0xFFFE0000),
                           ("OCM gateway counters (0xFFFFC008)", xp.A53_DIAG_ADDR),
                           ("OCM ring positions (0xFFFFC080)", 0xFFFFC080)):
        ok, err = write_back(x, address)
        c.check("write refused: " + label, (not ok) and err == ERR_WRITE_PROTECTED,
                "accepted" if ok else err_name(err))
        refused += 1
    counted = read_u32(x, sym["uz_xcp_write_denied_count"]) - denied_before
    c.check("every refused write counted in uz_xcp_write_denied_count", counted == refused,
            "%d of %d" % (counted, refused))


def check_reads(c, x):
    print("== Reads")
    for label, address, size in (("PL (0x80000000)", 0x80000000, 4),
                                 ("DDR of the A53 (0x10000000)", 0x10000000, 4),
                                 ("above the DDR of the R5 (0x48000000)", 0x48000000, 4),
                                 ("address 0 (null pointer)", 0x0, 4),
                                 ("8 bytes across the end of the DDR of the R5 (0x%08X)" % (R5_DDR_END - 4),
                                  R5_DDR_END - 4, 8)):
        ok, err = upload(x, address, size)
        c.check("read refused: " + label, (not ok) and err == ERR_ACCESS_DENIED, "accepted" if ok else err_name(err))


def check_write64(c, x, sym, read_only):
    """8-byte DOWNLOAD (uz_xcp_memory_write64): patterns over three adjacent
    counters that only a refused write or a DAQ start changes."""
    print("== 8-byte writes")
    names = ("uz_xcp_write_denied_count", "uz_xcp_daq_requested_bytes", "uz_xcp_daq_refused_count")
    base = min(sym[n] for n in names)
    if read_only:
        ok, err = write_back(x, base, 8)
        c.check("8-byte write refused (read-only build)", (not ok) and err == ERR_WRITE_PROTECTED,
                "accepted" if ok else err_name(err))
        return
    if sorted(sym[n] for n in names) != [base, base + 4, base + 8]:
        c.skip("8-byte writes", "the three counters are not adjacent in this build")
        return
    # The 12 bytes hold one 8-byte aligned address: the first or the second counter.
    aligned = base if base % 8 == 0 else base + 4
    original = x.short_upload(base, 12)
    for label, address, pattern in (("aligned", aligned, bytes.fromhex("1122334455667788")),
                                    ("aligned, other pattern", aligned, bytes.fromhex("ffffffff00000000")),
                                    ("unaligned", base + 1, bytes.fromhex("a1a2a3a4a5a6a7a8"))):
        before = x.short_upload(base, 12)
        ok, err = download(x, address, pattern)
        after = x.short_upload(base, 12)
        offset = address - base
        expected = before[:offset] + pattern + before[offset + 8:]
        c.check("8-byte write %s reads back" % label, ok and after == expected,
                err_name(err) if not ok else ("" if after == expected else "read %s" % after.hex()))
    download(x, base, original[:4])
    download(x, base + 4, original[4:8])
    download(x, base + 8, original[8:])
    c.check("counters restored after the 8-byte writes", x.short_upload(base, 12) == original)


def check_daq_limits(c, x):
    print("== DAQ configuration")
    command(x, bytes([0xD6]))
    command(x, bytes([0xD5, 0]) + struct.pack("<H", 1))
    command(x, bytes([0xD4, 0]) + struct.pack("<HB", 0, 1))
    command(x, bytes([0xD3, 0]) + struct.pack("<HBB", 0, 0, 2))
    command(x, bytes([0xE2, 0]) + struct.pack("<HBB", 0, 0, 0))
    ok, err = command(x, bytes([0xE1, 0xFF, MAX_ODT_ENTRY_SIZE + 1, 0]) + struct.pack("<I", OCM_TEST_AREA))
    c.check("ODT entry of %d bytes refused" % (MAX_ODT_ENTRY_SIZE + 1), (not ok) and err == ERR_OUT_OF_RANGE,
            "accepted" if ok else err_name(err))
    ok, err = command(x, bytes([0xE1, 0xFF, MAX_ODT_ENTRY_SIZE, 0]) + struct.pack("<I", OCM_TEST_AREA))
    c.check("ODT entry of %d bytes accepted" % MAX_ODT_ENTRY_SIZE, ok, "" if ok else err_name(err))
    ok, err = command(x, bytes([0xE0, 0x10]) + struct.pack("<HHBB", 0, 0, 2, 0))
    c.check("DAQ prescaler 2 refused (the engine has no prescaler)", (not ok) and err == ERR_OUT_OF_RANGE,
            "accepted" if ok else err_name(err))
    # How many ODT entries fit into the DAQ tables (XCP_DAQ_MEM_SIZE)?
    command(x, bytes([0xD6]))
    command(x, bytes([0xD5, 0]) + struct.pack("<H", 1))
    ok, err = command(x, bytes([0xD4, 0]) + struct.pack("<HB", 0, 50))
    entries = 0
    if ok:
        for odt in range(50):
            ok, err = command(x, bytes([0xD3, 0]) + struct.pack("<HBB", 0, odt, 255))
            if not ok:
                break
            entries += 255
    c.check("DAQ tables run out with ERR_MEMORY_OVERFLOW", (not ok) and err == ERR_MEMORY_OVERFLOW,
            "after %d entries in one list (%s)" % (entries, "no error" if ok else err_name(err)))
    command(x, bytes([0xD6]))


def check_daq_budget(c, x, sym, max_dto):
    print("== DAQ budget")
    budget = read_u32(x, sym["uz_xcp_daq_budget_bytes"])
    if budget > MAX_BUDGET_CHECKED:
        c.skip("DAQ budget", "uz_xcp_daq_budget_bytes is %d, raised by hand (xcp_poll.py --daq-budget?); "
               "a reset of the board restores it" % budget)
        return budget
    refused_before = read_u32(x, sym["uz_xcp_daq_refused_count"])
    stage, err = setup_daq(x, OCM_TEST_AREA, xp.stress_geometry(budget + 200, max_dto))
    if stage is None:
        x.daq_stop()
        x.drain(quiet_s=0.1, max_s=1.0)
    requested = read_u32(x, sym["uz_xcp_daq_requested_bytes"])
    refused = read_u32(x, sym["uz_xcp_daq_refused_count"]) - refused_before
    c.check("DAQ above the budget refused at the start",
            stage in ("START_STOP_DAQ_LIST", "START_STOP_SYNCH") and err == ERR_DAQ_CONFIG,
            "%d bytes per control cycle requested, %d allowed: %s" %
            (requested, budget, "it RUNS" if stage is None else "%s %s" % (stage, err_name(err))))
    c.check("refused start counted in uz_xcp_daq_refused_count", refused == 1, "+%d" % refused)
    command(x, bytes([0xD6]))
    return budget


def check_robustness(c, ip, port, sym, budget):
    print("== Robustness")
    x = xp.XcpUdp(ip, port)
    x.connect()
    malformed_before = xp.read_a53_diag(x).get("uz_xcp_gateway_rx_malformed_count")
    junk_datagrams = (bytes(300),                                      # first frame of length 0
                      struct.pack("<HH", 5, 0) + b"\xff",                # frame of 5 bytes with 1 byte
                      struct.pack("<HH", 249, 0) + bytes([0xFF]) * 249)  # frame longer than MAX_CTO (248)
    junk = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    for datagram in junk_datagrams:
        junk.sendto(datagram, (ip, port))
    junk.close()
    time.sleep(0.1)
    name = "session survives datagrams with a frame of length 0, a truncated and a too long frame"
    try:
        read_u32(x, sym["uz_xcp_control_cycle_count"])
        c.check(name, True)
    except (TimeoutError, RuntimeError) as e:
        c.check(name, False, str(e))
    malformed_after = xp.read_a53_diag(x).get("uz_xcp_gateway_rx_malformed_count")
    name = "the %d datagrams counted in uz_xcp_gateway_rx_malformed_count" % len(junk_datagrams)
    if malformed_before is None or malformed_after is None:
        c.check(name, False, "A53 counters not readable")
    else:
        c.check(name, malformed_after - malformed_before == len(junk_datagrams),
                "+%d" % (malformed_after - malformed_before))
    r5_before = {n: read_u32(x, sym[n]) for n in R5_LOSS_COUNTERS}
    a53_before = xp.read_a53_diag(x)
    x.disconnect()
    x.close()

    load = min(RECONNECT_LOAD_BYTES, budget * 3 // 4)
    failures = 0
    for i in range(RECONNECT_CYCLES):
        z = xp.XcpUdp(ip, port)
        z.sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 32 * 1024 * 1024)
        try:
            info = z.connect()
            stage, err = setup_daq(z, OCM_TEST_AREA, xp.stress_geometry(load, info["max_dto"]))
            if stage is not None:
                raise RuntimeError("%s refused (%s)" % (stage, err_name(err)))
            time.sleep(0.3)
            z.daq_stop()
            z.drain(quiet_s=0.1, max_s=1.0)
            z.disconnect()
        except (TimeoutError, RuntimeError, OSError) as e:
            failures += 1
            print("    cycle %d: %s" % (i + 1, e))
        finally:
            z.close()
    c.check("%d cycles: connect, DAQ of %d bytes per control cycle, stop, disconnect" % (RECONNECT_CYCLES, load),
            failures == 0, "%d failed" % failures)

    y = xp.XcpUdp(ip, port)
    y.connect()
    r5_after = {n: read_u32(y, sym[n]) for n in R5_LOSS_COUNTERS}
    a53_after = xp.read_a53_diag(y)
    y.disconnect()
    y.close()
    for n in R5_LOSS_COUNTERS:
        c.check("%s unchanged" % n, r5_after[n] == r5_before[n], "+%d" % (r5_after[n] - r5_before[n]))
    for n in A53_LOSS_COUNTERS:
        if n not in a53_before or n not in a53_after:
            c.check("%s unchanged" % n, False, "A53 counters not readable")
        else:
            c.check("%s unchanged" % n, a53_after[n] == a53_before[n], "+%d" % (a53_after[n] - a53_before[n]))


def main():
    ap = argparse.ArgumentParser(description="Functional checks of the UltraZohm XCP slave (no CANape needed).")
    ap.add_argument("--ip", required=True, help="UltraZohm board IP address")
    ap.add_argument("--port", type=int, default=5556, help="XCP UDP port (default 5556)")
    ap.add_argument("--elf", default=xp.DEFAULT_ELF_R5, help="R5 ELF of the firmware on the board "
                    "(default: vitis/workspace/Baremetal/Debug/Baremetal.elf of this repository)")
    ap.add_argument("--nm", default=xp.DEFAULT_NM_R5, help="path to nm (default: the Vitis armr5 nm)")
    ap.add_argument("--read-only", action="store_true",
                    help="the R5 was built with UZ_XCP_READ_ONLY 1: every write must be refused")
    args = ap.parse_args()

    sym = xp.nm_lookup(args.elf, args.nm, SYMBOLS)
    missing = [n for n in SYMBOLS if n not in sym]
    if missing:
        print("[x] not in %s: %s" % (args.elf, ", ".join(missing)))
        return 2
    x = xp.XcpUdp(args.ip, args.port)
    x.sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 32 * 1024 * 1024)
    try:
        info = x.connect()
        command(x, bytes([0xDD, 0x00]))  # stop DAQ that an earlier master left running
        x.drain(quiet_s=0.1, max_s=1.0)
        first = read_u32(x, sym["uz_xcp_control_cycle_count"])
        time.sleep(0.05)
        if read_u32(x, sym["uz_xcp_control_cycle_count"]) == first:
            print("[x] uz_xcp_control_cycle_count does not count: %s does not belong to the firmware "
                  "on the board" % args.elf)
            return 2
    except (TimeoutError, RuntimeError, OSError) as e:
        print("[x] no XCP connection to %s:%d: %s" % (args.ip, args.port, e))
        return 2
    print("connected to %s:%d (MAX_CTO=%d MAX_DTO=%d), symbols from %s"
          % (args.ip, args.port, info["max_cto"], info["max_dto"], args.elf))

    c = Checks()
    check_writes(c, x, sym, args.read_only)
    check_reads(c, x)
    check_write64(c, x, sym, args.read_only)
    check_daq_limits(c, x)
    budget = check_daq_budget(c, x, sym, info["max_dto"])
    x.disconnect()
    x.close()
    check_robustness(c, args.ip, args.port, sym, budget)

    print("\n%d of %d checks passed" % (c.passed(), len(c.results)))
    return 0 if c.passed() == len(c.results) else 1


if __name__ == "__main__":
    sys.exit(main())
