#!/usr/bin/env python
"""XCP benchmark of the UltraZohm with pyxcp, an XCP master that does not
share code with the UltraZohm's own test tools.

It runs against the firmware on the board and checks:

1. CONNECT and what the slave reports: identification, DAQ processor,
   timestamp resolution, event channels.
2. Command round trip: SHORT_UPLOAD of 4 bytes, --commands times, no DAQ.
3. DAQ on event 0 (DAQ_R5, every control cycle) for each load of --loads, in
   bytes per control cycle. Two DAQ lists run on the event:
   - uz_xcp_control_cycle_count alone, with the time stamp of the event:
     every sample must carry the count of the sample before plus 1, and the
     time stamps show the period of the control interrupt,
   - the load: a block of the OCM test area.
   Every value of the transport layer counter must arrive once, and the loss
   counters of the UltraZohm must not change. The UltraZohm reports a message
   it lost as a gap in the transport layer counter, so a gap that its loss
   counters do not explain was lost after the UltraZohm: on the network or
   in the PC.

The DTOs are checked as raw frames, not decoded value by value: pyxcp decodes
in Python, which does not keep up with 40,000 samples of 150 values per
second, while its receive path does.

A load above the DAQ budget of the R5 is refused by the firmware; this is
reported, not counted as a failure.

usage:
    pip install pyxcp                      (tested with pyxcp 0.30.5)
    python tools/xcp_test/xcp_bench_pyxcp.py --ip 192.168.1.233
    python tools/xcp_test/xcp_bench_pyxcp.py --ip 192.168.1.233 --loads 300 938 1200 --seconds 60

The symbol addresses come from the R5 ELF in the workspace (--elf), which must
be the firmware on the board. pyxcp may warn "Response wait extended by DAQ
traffic": a command response waited behind DAQ data, which is expected.
Exit code: 0 = passed, 1 = no connection or the setup failed, 2 = data was
lost in the UltraZohm or a check failed, 3 = data was lost after the
UltraZohm (network, PC).
"""

import argparse
import os
import statistics
import struct
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import xcp_poll as xp  # noqa: E402  (ELF symbols, counter addresses, transport counter check)

OCM_TEST_AREA = 0xFFFC1000  # OCM bank 0 behind the boot handshakes, 60 KB, unused at run time
OCM_TEST_AREA_BYTES = 60 * 1024
DAQ_R5_EVENT = 0
CYCLE_SYMBOL = "uz_xcp_control_cycle_count"
CYCLE_DAQ_LIST = 0  # the first DAQ list given to pyxcp
R5_LOSS = ("uz_xcp_transport_dto_lost_count", "uz_xcp_transport_response_lost_count")
A53_LOSS = ("uz_xcp_gateway_daq_queue_dropped_dto_count", "uz_xcp_gateway_response_queue_dropped_count",
            "uz_xcp_gateway_sendto_dropped_count")
ERR_DAQ_CONFIG = "ERR_DAQ_CONFIG"
LOST_AFTER = "lost after the UltraZohm"
NS_PER_UNIT = {"NS": 1, "US": 1000, "MS": 1000000, "S": 1000000000}


def pyxcp_application(args):
    """The pyxcp application object; pyxcp reads its configuration file from
    the command line, the board address comes from --ip."""
    from pyxcp.config import get_application
    argv = sys.argv
    sys.argv = [argv[0], "-c", args.config]
    try:
        app = get_application(options=[])
    finally:
        sys.argv = argv
    app.transport.eth.host = args.ip
    app.transport.eth.port = args.port
    return app


def unit_ns(unit):
    """Nanoseconds of an XCP time unit such as DAQ_TIMESTAMP_UNIT_10US or
    EVENT_CHANNEL_TIME_UNIT_100NS."""
    text = str(unit).rsplit("_", 1)[-1]
    digits = "".join(ch for ch in text if ch.isdigit())
    return int(digits or "1") * NS_PER_UNIT[text.lstrip("0123456789")]


def make_policy_class():
    from pyxcp.daq_stim import DaqOnlinePolicy
    from pyxcp.transport.base import FrameCategory
    received = {int(FrameCategory.RESPONSE), int(FrameCategory.EVENT), int(FrameCategory.SERV),
                int(FrameCategory.DAQ)}
    daq_frame = int(FrameCategory.DAQ)

    class BenchPolicy(DaqOnlinePolicy):
        """Checks every received message; DTOs are not decoded by pyxcp."""

        def __init__(self, daq_lists):
            super().__init__(daq_lists)
            self.ctr = xp.CtrCheck()
            self.daq_frames = 0
            self.daq_bytes = 0
            self.samples = 0
            self.first_cycle = None
            self.last_cycle = None
            self.last_stamp = None
            self.bad_cycle_steps = 0
            self.stamp_steps = []

        def initialize(self):
            pass

        def finalize(self):
            pass

        def feed(self, frame_cat, counter, timestamp, payload):
            category = int(frame_cat)
            if category in received:
                self.ctr.add(counter)
            if category != daq_frame:
                super().feed(frame_cat, counter, timestamp, payload)
                return
            self.daq_frames += 1
            self.daq_bytes += len(payload)
            # ODT header [relative ODT][fill][DAQ list u16], then the time stamp
            # of the first ODT and the cycle count
            if payload[0] == 0 and (payload[2] | (payload[3] << 8)) == CYCLE_DAQ_LIST and len(payload) >= 12:
                stamp, cycle = struct.unpack_from("<II", payload, 4)
                if self.last_cycle is not None:
                    if ((cycle - self.last_cycle) & 0xFFFFFFFF) != 1:
                        self.bad_cycle_steps += 1
                    self.stamp_steps.append((stamp - self.last_stamp) & 0xFFFFFFFF)
                else:
                    self.first_cycle = cycle
                self.last_cycle = cycle
                self.last_stamp = stamp
                self.samples += 1

    return BenchPolicy


def make_daq_lists(load_bytes, cycle_address):
    from pyxcp.daq_stim import DaqList
    words = max(1, min(load_bytes, OCM_TEST_AREA_BYTES) // 8)
    cycle_list = DaqList(name="cycle", event_num=DAQ_R5_EVENT, stim=False, enable_timestamps=True,
                         measurements=[(CYCLE_SYMBOL, cycle_address, 0, "U32")], priority=0, prescaler=1)
    load_list = DaqList(name="load", event_num=DAQ_R5_EVENT, stim=False, enable_timestamps=True,
                        measurements=[("ocm_%05X" % (8 * i), OCM_TEST_AREA + 8 * i, 0, "U64") for i in range(words)],
                        priority=0, prescaler=1)
    return [cycle_list, load_list], 8 * words


def read_counters(x, r5_addresses):
    values = {}
    for name, address in r5_addresses.items():
        values[name] = struct.unpack("<I", x.shortUpload(4, address))[0]
    raw = x.shortUpload(4 * len(xp.A53_DIAG_COUNTERS), xp.A53_DIAG_ADDR)
    for i, name in enumerate(xp.A53_DIAG_COUNTERS):
        values[name] = struct.unpack_from("<I", raw, 4 * i)[0]
    return values


def show_slave(x):
    """Prints what the slave reports; returns the period of event 0 in time
    stamp ticks and the tick in ns (None if unknown)."""
    print("[+] connected: MAX_CTO %d, MAX_DTO %d" % (x.slaveProperties.maxCto, x.slaveProperties.maxDto))
    for mode in (0, 1):
        try:
            print("    GET_ID %d        '%s'" % (mode, x.identifier(mode)))
        except Exception as e:  # noqa: BLE001 - optional information
            print("    GET_ID %d        not available (%s)" % (mode, e))
    info = x.getDaqInfo(include_event_lists=True)
    print("    DAQ processor   %s" % info.get("processor", {}))
    resolution = info.get("resolution", {})
    print("    resolution      %s" % resolution)
    channels = info.get("channels", [])
    for i, channel in enumerate(channels):
        print("    event %d         %s, cycle %s x %s" % (i, channel.get("name"), channel.get("cycle"), channel.get("unit")))
    try:
        tick_ns = resolution["timestampTicks"] * unit_ns(resolution["timestampMode"]["unit"])
        cycle_ns = channels[DAQ_R5_EVENT]["cycle"] * unit_ns(channels[DAQ_R5_EVENT]["unit"])
        return cycle_ns / tick_ns, tick_ns
    except (KeyError, IndexError, TypeError, ValueError):
        return None, None


def command_round_trips(x, address, count):
    times = []
    for _ in range(count):
        start = time.perf_counter()
        x.shortUpload(4, address)
        times.append((time.perf_counter() - start) * 1e6)
    times.sort()
    print("[+] %d x SHORT_UPLOAD of 4 bytes: median %.0f us, p99 %.0f us, max %.0f us" %
          (count, statistics.median(times), times[int(0.99 * (len(times) - 1))], times[-1]))


def run_load(app, master_class, policy_class, args, load, symbols, tick_ns):
    daq_lists, load_block_bytes = make_daq_lists(load, symbols[CYCLE_SYMBOL])
    policy = policy_class(daq_lists)
    r5_addresses = {name: symbols[name] for name in R5_LOSS if name in symbols}
    print("\n[i] load %d bytes per control cycle (+ 4 bytes cycle count), %g s" % (load_block_bytes, args.seconds))
    with master_class(app.transport.layer, config=app, policy=policy) as x:
        x.connect()
        before = read_counters(x, r5_addresses)
        policy.setup()
        try:
            policy.start()
        except Exception as e:  # noqa: BLE001 - pyxcp raises its own error types
            if ERR_DAQ_CONFIG in str(e):
                print("[i] refused by the DAQ budget of the R5 (ERR_DAQ_CONFIG), not measured")
                x.disconnect()
                return "refused"
            raise
        start = time.perf_counter()
        time.sleep(args.seconds)
        policy.stop()
        duration = time.perf_counter() - start
        time.sleep(0.5)  # the last DTOs and the stop response
        after = read_counters(x, r5_addresses)
        x.disconnect()

    expected = 0 if policy.first_cycle is None else ((policy.last_cycle - policy.first_cycle) & 0xFFFFFFFF) + 1
    missing_samples = expected - policy.samples
    lost_in_ecu = {name: (after[name] - before[name]) & 0xFFFFFFFF for name in R5_LOSS + A53_LOSS if name in after}
    reported = sum(v for name, v in lost_in_ecu.items() if name != "uz_xcp_gateway_sendto_dropped_count")
    gaps = policy.ctr.missing()
    print("    samples         %d received, %d expected from the cycle count, %d missing, %d steps other than +1" %
          (policy.samples, expected, missing_samples, policy.bad_cycle_steps))
    if policy.stamp_steps and tick_ns:
        steps = [s * tick_ns / 1000.0 for s in policy.stamp_steps]
        print("    period          %.3f us mean, %.3f min, %.3f max (time stamps of the event)" %
              (statistics.fmean(steps), min(steps), max(steps)))
    print("    rate            %.1f samples/s, %.1f Mbit/s of DTOs" %
          (policy.samples / duration, policy.daq_bytes * 8 / duration / 1e6))
    print("    counter         %d gaps (%d reported by the UltraZohm, %d after it), %d repeated, %d late" %
          (gaps, reported, gaps - reported, policy.ctr.dup, policy.ctr.late))
    print("    UltraZohm       " + ", ".join("%s +%d" % (name, delta) for name, delta in lost_in_ecu.items()))
    if policy.samples == 0 or policy.ctr.dup or policy.bad_cycle_steps or any(lost_in_ecu.values()):
        verdict = "failed"
    elif gaps or missing_samples:
        verdict = LOST_AFTER
    else:
        verdict = "passed"
    print("    %s" % verdict.upper())
    return verdict


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--ip", required=True, help="IP address of the UltraZohm")
    ap.add_argument("--port", type=int, default=5556, help="XCP UDP port (default 5556)")
    ap.add_argument("--loads", type=int, nargs="+", default=[300, 938],
                    help="DAQ loads in bytes per control cycle (default 300 938; 938 bytes are 300 Mbit/s at 40 kHz)")
    ap.add_argument("--seconds", type=float, default=20.0, help="measuring time per load (default 20)")
    ap.add_argument("--commands", type=int, default=400, help="command round trips (default 400)")
    ap.add_argument("--elf", default=xp.DEFAULT_ELF_R5, help="R5 ELF of the firmware on the board")
    ap.add_argument("--nm", default=xp.DEFAULT_NM_R5, help="nm of the R5 toolchain")
    ap.add_argument("--config", default=os.path.join(HERE, "pyxcp_conf_uz.py"), help="pyxcp configuration file")
    args = ap.parse_args()

    symbols = xp.nm_lookup(args.elf, args.nm, [CYCLE_SYMBOL, *R5_LOSS])
    if CYCLE_SYMBOL not in symbols:
        print("[x] %s not found in %s" % (CYCLE_SYMBOL, args.elf))
        return 1
    try:
        import pyxcp
        from pyxcp.master import Master
    except ImportError:
        print("[x] pyxcp is not installed: pip install pyxcp")
        return 1
    print("[i] pyxcp %s, UltraZohm %s:%d, ELF %s" % (getattr(pyxcp, "__version__", "?"), args.ip, args.port, args.elf))
    app = pyxcp_application(args)
    policy_class = make_policy_class()
    try:
        with Master(app.transport.layer, config=app) as x:
            x.connect()
            _, tick_ns = show_slave(x)
            command_round_trips(x, symbols[CYCLE_SYMBOL], args.commands)
            x.disconnect()
        results = [run_load(app, Master, policy_class, args, load, symbols, tick_ns) for load in args.loads]
    except Exception as e:  # noqa: BLE001 - report any pyxcp or socket error
        print("\n[x] %s: %s" % (type(e).__name__, e))
        return 1
    print("\n[%s] %d passed, %d failed, %d lost data after the UltraZohm, %d refused by the DAQ budget" %
          ("+" if results.count("passed") + results.count("refused") == len(results) else "x",
           results.count("passed"), results.count("failed"), results.count(LOST_AFTER),
           results.count("refused")))
    if "failed" in results:
        return 2
    return 3 if LOST_AFTER in results else 0


if __name__ == "__main__":
    sys.exit(main())
