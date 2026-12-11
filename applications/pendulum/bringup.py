#!/usr/bin/env python3
"""Bring-up of the pendulum bench, step by step (CONTRACT.md section 4).

Recommended order on a new bench (see also BRINGUP.md):

    bringup.py check-cart        # power off: move the cart by hand end to end -> linear vs motor encoder
    bringup.py check-pendulum    # power off: swing the pendulum by hand -> angle, direction, index
    bringup.py zero --x --theta  # cart in the middle, pendulum hanging at rest -> set both zeros
    bringup.py offset            # motor uncoupled on the bench: estimate the electrical encoder offset
    bringup.py speed --rpm 100   # current + speed loop (belt coupled: the cart moves! keep it short)
    bringup.py home              # optional: auto-home against the left end stop, then catch to x = 0
    bringup.py catch             # non-RL catch: cart to x = 0, pendulum hanging (stable equilibrium)
    bringup.py sysid-pendulum    # free swing of the hanging pendulum -> damping / inertia suggestion
    bringup.py idle

Every command connects through ultrazohm_cli (or --fake), records the 40 contract channels and
leaves the platform idle (Stop) at the end. Durations are recorded time (10 kHz rows).
"""

from __future__ import annotations

import argparse
import contextlib
import math
import sys
import time
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from applications.pendulum.pendulum import params as params_module
from applications.pendulum.pendulum import uz_bench as ub

RUNS = Path(__file__).resolve().parent / "runs"


def monitor(bench, seconds, every=0.5, show=None, stop=None):
    """Print the newest row every `every` recorded seconds for `seconds`; returns all rows read."""
    import polars as pl

    start = position = bench.position()
    frames, last_print = [], -every
    try:
        while True:
            stop_pos = bench.position()
            if stop_pos > position:
                frames.append(bench.read(position, stop_pos))
                position = stop_pos
            elapsed = (position - start) / ub.SAMPLE_RATE_HZ
            if frames and show is not None and elapsed - last_print >= every:
                show(frames[-1].row(-1, named=True), elapsed)
                last_print = elapsed
            if bench.platform() == ub.PLATFORM_ERROR:
                print("platform tripped (error state)")
                break
            if elapsed >= seconds or (frames and stop is not None and stop(frames[-1].row(-1, named=True))):
                break
            time.sleep(bench.poll)
    except KeyboardInterrupt:
        print("stopped by the user")
    return pl.concat(frames) if frames else None


def cmd_idle(bench, args):
    bench.disarm()
    bench.set_mode(ub.MODE_IDLE)
    print("idle, power stage off")


def cmd_check_cart(bench, args):
    bench.disarm()
    bench.set_mode(ub.MODE_CHECK_CART)
    print("Power stage is off. Move the cart slowly by hand from one end stop to the other and back.")
    rows = monitor(bench, args.duration, show=lambda r, t: print(
        f"t={t:5.1f}s  x={r[ub.X]:+.4f} m  x_motor={r['JSO_pd_x_motor']:+.4f} m  "
        f"diff={1e3 * (r[ub.X] - r['JSO_pd_x_motor']):+.2f} mm"))
    if rows is None:
        return 1
    x, xm = rows[ub.X].to_numpy(), rows["JSO_pd_x_motor"].to_numpy()
    span = float(x.max() - x.min())
    diff = np.abs((x - x[0]) - (xm - xm[0]))
    stroke = bench.P["mechanics"]["stroke_m"]
    ok = span > 0.7 * stroke and diff.max() < 2e-3
    print(f"travel {span:.3f} m of {stroke:.2f} m stroke, max |x - x_motor| drift {1e3 * diff.max():.2f} mm "
          f"-> {'PASS' if ok else 'FAIL'}")
    if span > 0.05 and np.corrcoef(x, xm)[0, 1] < 0:
        print("x and x_motor have opposite signs: fix the counting direction of one encoder")
    bench.set_mode(ub.MODE_IDLE)
    return 0 if ok else 1


def cmd_check_pendulum(bench, args):
    bench.disarm()
    bench.set_mode(ub.MODE_CHECK_PENDULUM)
    print("Power stage is off. Swing the pendulum by hand: hanging = +-pi, bob towards +x -> theta "
          "goes from pi towards pi/2 (sin theta > 0). Let it hang at rest at the end.")
    rows = monitor(bench, args.duration, show=lambda r, t: print(
        f"t={t:5.1f}s  theta={r[ub.THETA]:+.3f} rad  theta_dot={r[ub.THETA_DOT]:+.3f} rad/s"))
    if rows is None:
        return 1
    theta = rows[ub.THETA].to_numpy()
    s = np.sin(theta)
    final = theta[-int(0.5 * ub.SAMPLE_RATE_HZ):]
    hanging = abs(abs(float(np.median(final))) - math.pi)
    ok = s.max() > 0.1 and s.min() < -0.1 and hanging < 0.05
    print(f"sin(theta) range [{s.min():+.2f}, {s.max():+.2f}], final |theta| - pi = {hanging:.3f} rad "
          f"-> {'PASS' if ok else 'FAIL (swing both ways, set the zero with zero --theta)'}")
    bench.set_mode(ub.MODE_IDLE)
    return 0 if ok else 1


def cmd_zero(bench, args):
    if not (args.x or args.theta):
        args.x = args.theta = True
    if args.x:
        if not args.yes:
            input("Cart exactly at the middle mark? Press Enter to set x = 0 ...")
        bench.button(ub.BUTTON_ZERO_X)
    if args.theta:
        if not args.yes:
            input("Pendulum hanging at rest? Press Enter to set theta = pi ...")
        bench.button(ub.BUTTON_ZERO_THETA)
    time.sleep(0.1)
    row = bench.latest()
    print(f"x = {row[ub.X]:+.4f} m, theta = {row[ub.THETA]:+.4f} rad")
    return 0


def cmd_offset(bench, args):
    if not args.yes:
        input("Motor uncoupled and free to turn (lying on the bench)? Press Enter to start ...")
    bench.set_mode(ub.MODE_OFFSET_ID)
    before = float(bench.latest()["JSO_pd_theta_offset"])
    bench.arm()
    rows = monitor(bench, args.duration, show=lambda r, t: print(
        f"t={t:5.1f}s  n={r['JSO_pd_n_motor']:+7.1f} rpm  offset={r['JSO_pd_theta_offset']:+.4f} rad"),
        stop=lambda r: abs(r["JSO_pd_theta_offset"] - before) > 1e-6)
    bench.disarm()
    offset = float(rows["JSO_pd_theta_offset"].to_numpy()[-1]) if rows is not None else float("nan")
    print(f"electrical offset: {offset:+.5f} rad (previous {before:+.5f}); "
          "enter it as PD-Offset or in the firmware config to keep it after a restart")
    bench.set_mode(ub.MODE_IDLE)
    return 0 if abs(offset - before) > 1e-6 else 1


def cmd_speed(bench, args):
    if abs(args.rpm) > 300 and not args.yes:
        input(f"{args.rpm} rpm moves the cart at {args.rpm / 60 * bench.P['mechanics']['feed_m_per_rev']:.2f} m/s. "
              "Enter to continue ...")
    bench.set_fields(**{"PD-n-Ref": 0.0})
    bench.set_mode(ub.MODE_SPEED)
    bench.arm()
    bench.set_fields(**{"PD-n-Ref": args.rpm})
    monitor(bench, args.duration, show=lambda r, t: print(
        f"t={t:5.1f}s  n_ref={r['JSO_pd_n_ref']:+7.1f}  n={r['JSO_pd_n_motor']:+7.1f} rpm  "
        f"iq={r['JSO_pd_iq']:+.2f} A  x={r[ub.X]:+.3f} m"),
        stop=lambda r: abs(r[ub.X]) > bench.P["limits"]["x_soft_m"])
    bench.set_fields(**{"PD-n-Ref": 0.0})
    bench.disarm()
    bench.set_mode(ub.MODE_IDLE)
    return 0


def cmd_home(bench, args):
    bench.set_fields(**{"PD-Home-Iq": args.current, "PD-x-Ref": 0.0})
    bench.set_mode(ub.MODE_AUTO_HOME)
    bench.arm()
    rows = monitor(bench, args.duration, show=lambda r, t: print(
        f"t={t:5.1f}s  mode={ub.MODE_NAMES.get(int(r[ub.MODE]), r[ub.MODE])}  x={r[ub.X]:+.4f} m"),
        stop=lambda r: int(r[ub.MODE]) == ub.MODE_CATCH and abs(r[ub.X]) < 0.005 and abs(r[ub.X_DOT]) < 0.005)
    ok = rows is not None and int(rows[ub.MODE].to_numpy()[-1]) == ub.MODE_CATCH
    print("homed, cart caught at x = 0" if ok else "homing did not finish")
    if not args.keep:
        bench.disarm()
        bench.set_mode(ub.MODE_IDLE)
    return 0 if ok else 1


def cmd_catch(bench, args):
    bench.set_fields(**{"PD-x-Ref": args.x_ref})
    bench.set_mode(ub.MODE_CATCH)
    bench.arm()
    monitor(bench, args.duration, show=lambda r, t: print(
        f"t={t:5.1f}s  x={r[ub.X]:+.4f} m  x_dot={r[ub.X_DOT]:+.3f}  theta={r[ub.THETA]:+.3f}  "
        f"iq={r['JSO_pd_iq']:+.2f} A"))
    if not args.keep:
        bench.disarm()
        bench.set_mode(ub.MODE_IDLE)
    return 0


def fit_free_swing(t, theta, P):
    """Damped oscillation of the hanging pendulum -> natural frequency, damping ratio, suggestions.

    phi = wrap(theta - pi); peaks of |phi| give the logarithmic decrement (viscous part) and the
    period; J_pivot = m g c / omega_n^2 (small angles), b = 2 zeta omega_n J.
    """
    phi = np.angle(np.exp(1j * (np.asarray(theta) - math.pi)))
    # zero crossings in both directions: half periods and half-wave peaks
    crossings = np.flatnonzero(np.sign(phi[:-1]) * np.sign(phi[1:]) < 0)
    if crossings.size < 3:
        raise ValueError("not enough oscillations; deflect the pendulum further and record longer")
    tc = t[crossings] + (t[crossings + 1] - t[crossings]) * (phi[crossings] / (phi[crossings] - phi[crossings + 1]))
    period = 2.0 * float(np.median(np.diff(tc)))
    peaks = np.array([np.max(np.abs(phi[a:b + 1])) for a, b in zip(crossings[:-1], crossings[1:])])
    peaks = peaks[peaks > 0.01]
    if peaks.size < 2:
        raise ValueError("oscillation decays too fast to fit")
    # successive half-wave peaks: ratio exp(-delta/2)
    delta = 2.0 * float(np.mean(np.log(peaks[:-1] / peaks[1:])))
    zeta = delta / math.sqrt(4 * math.pi**2 + delta**2)
    omega_d = 2 * math.pi / period
    omega_n = omega_d / math.sqrt(1 - zeta**2)
    m = P["mechanics"]
    J = m["pendulum_mass_kg"] * m["gravity_m_per_s2"] * m["pendulum_com_m"] / omega_n**2
    b = 2 * zeta * omega_n * J
    return {"period_s": period, "omega_n_rad_s": omega_n, "zeta": zeta, "log_decrement": delta,
            "pendulum_inertia_pivot_kgm2": J, "pendulum_damping_Nms_per_rad": b, "peaks": peaks.tolist()}


def cmd_sysid_pendulum(bench, args):
    bench.disarm()
    bench.set_mode(ub.MODE_CHECK_PENDULUM)
    if not args.yes:
        print("Deflect the hanging pendulum by about 30 deg, hold it still, release it. Recording ...")
    rows = monitor(bench, args.duration)
    bench.set_mode(ub.MODE_IDLE)
    if rows is None:
        return 1
    theta = rows[ub.THETA].to_numpy()
    moving = np.flatnonzero(np.abs(rows[ub.THETA_DOT].to_numpy()) > 0.2)
    if moving.size == 0:
        print("the pendulum did not move")
        return 1
    theta = theta[moving[0]:]
    t = np.arange(theta.size) / ub.SAMPLE_RATE_HZ
    fit = fit_free_swing(t, theta, bench.P)
    m = bench.P["mechanics"]
    print(f"period {fit['period_s']:.3f} s, omega_n {fit['omega_n_rad_s']:.3f} rad/s, zeta {fit['zeta']:.4f}")
    print(f"suggested pendulum_inertia_pivot_kgm2 = {fit['pendulum_inertia_pivot_kgm2']:.5f} "
          f"(now {m['pendulum_inertia_pivot_kgm2']})")
    print(f"suggested pendulum_damping_Nms_per_rad = {fit['pendulum_damping_Nms_per_rad']:.5f} "
          f"(now {m['pendulum_damping_Nms_per_rad']}); a decay that is linear rather than exponential "
          "means Coulomb friction (pendulum_coulomb_Nm)")
    return 0


COMMANDS = {
    "idle": cmd_idle, "check-cart": cmd_check_cart, "check-pendulum": cmd_check_pendulum, "zero": cmd_zero,
    "offset": cmd_offset, "speed": cmd_speed, "home": cmd_home, "catch": cmd_catch,
    "sysid-pendulum": cmd_sysid_pendulum,
}


def parse_args(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ub.add_session_arguments(parser)
    parser.add_argument("--yes", action="store_true", help="do not ask for confirmation")
    sub = parser.add_subparsers(dest="command", required=True)
    defaults = {"check-cart": 60.0, "check-pendulum": 30.0, "offset": 30.0, "speed": 3.0, "home": 30.0,
                "catch": 10.0, "sysid-pendulum": 15.0}
    for name in COMMANDS:
        p = sub.add_parser(name)
        if name in defaults:
            p.add_argument("--duration", type=float, default=defaults[name], help="recorded seconds")
    sub.choices["zero"].add_argument("--x", action="store_true", help="set x = 0 here")
    sub.choices["zero"].add_argument("--theta", action="store_true", help="set theta = pi (hanging) here")
    sub.choices["speed"].add_argument("--rpm", type=float, required=True)
    sub.choices["home"].add_argument("--current", type=float, default=1.0, help="homing current limit [A]")
    for name in ("home", "catch"):
        sub.choices[name].add_argument("--keep", action="store_true", help="stay in control afterwards")
    sub.choices["catch"].add_argument("--x-ref", type=float, default=0.0)
    return parser.parse_args(argv)


def main(argv=None):
    args = parse_args(argv)
    P = params_module.load(args.params)
    output = RUNS / f"bringup_{time.strftime('%Y%m%d_%H%M%S')}_{args.command}"
    with ub.session(args, P, output, name="pendulum-bringup") as (bench, _uz):
        try:
            return COMMANDS[args.command](bench, args)
        finally:
            with contextlib.suppress(Exception):
                if args.command not in ("home", "catch") or not getattr(args, "keep", False):
                    bench.disarm()


if __name__ == "__main__":
    sys.exit(main())
