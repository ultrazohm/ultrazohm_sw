"""Watch the pendulum-on-cart actor in real time: MuJoCo Studio (browser) + live UZ DataViewer.

Standalone (no training)::

    .venv/bin/python -m applications.pendulum.watch --checkpoint applications/pendulum/checkpoints/sim_pretrained
    .venv/bin/python -m applications.pendulum.watch --random-actor --no-dataviewer
    # browser: http://localhost:8080   DataViewer workspace: http://localhost:11001/   device: <host>:11000

From training (``train_sim.py --watch``)::

    from applications.pendulum import watch
    handle = watch.start(P, lambda: agent, noise=noise.Gaussian(0.2))   # non-blocking
    ... training loop updates `agent` ...
    handle.stop()

``start()`` never blocks: MuJoCo Studio's web viewer runs in its own daemon thread
(``mujoco.studio.launch_web.launch``) and the simulation / DataViewer run in another daemon
thread, so the caller's thread (e.g. the JAX training loop) stays free. ``policy_provider`` is
called from the watch thread about every 0.5 s and may return a DDPG agent, a list of
``(W[in, out], b)`` layers, or a callable ``obs -> action``; return the current object, it is
read without copying device buffers more often than that.
"""

from __future__ import annotations

import argparse
import signal
import sys
import threading
import time
from pathlib import Path

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from applications.pendulum.pendulum import params as params_mod  # noqa: E402
from applications.pendulum.pendulum.live_viewer import LiveWatch, PolicyProvider, random_layers  # noqa: E402


def start(
    P: dict,
    policy_provider: PolicyProvider | None,
    *,
    noise=None,
    http_port: int | None = 8080,
    dataviewer: bool = True,
    dataviewer_port: int = 11000,
    catalog_port: int = 11001,
    randomize: bool = False,
    host: str = "0.0.0.0",
    seed: int = 0,
    speed: float = 1.0,
) -> LiveWatch:
    """Start watch mode in background threads and return the handle (``.stop()``, ``.check()``).

    ``http_port=None`` disables the browser viewer, ``dataviewer=False`` the fake UZ device.
    """
    handle = LiveWatch(
        P,
        policy_provider,
        noise=noise,
        http_port=http_port,
        dataviewer=dataviewer,
        dataviewer_port=dataviewer_port,
        catalog_port=catalog_port,
        randomize=randomize,
        host=host,
        seed=seed,
        speed=speed,
    )
    if http_port is not None:
        print(f"MuJoCo Studio: http://localhost:{http_port}", flush=True)
    if handle.server is not None:
        print(
            f"UZ DataViewer device: {host}:{handle.server.port} | workspace: http://localhost:{handle.server.config_port}/",
            flush=True,
        )
    return handle


def run_blocking(handle: LiveWatch, duration: float | None = None) -> None:
    """Keep the calling thread alive until Ctrl-C / duration / viewer exit, then stop."""
    stop = threading.Event()
    if threading.current_thread() is threading.main_thread():
        signal.signal(signal.SIGTERM, lambda *_: stop.set())
    end = None if duration is None else time.monotonic() + duration
    try:
        while not stop.is_set() and handle.is_running():
            handle.check()
            if end is not None and time.monotonic() >= end:
                break
            if handle.handle is None and handle.http_port is not None and handle.server is None:
                break  # browser viewer closed and nothing else to serve
            time.sleep(0.2)
    except KeyboardInterrupt:
        print("\nShutting down.", flush=True)
    finally:
        handle.stop()


def _checkpoint_provider(path: str):
    from applications.pendulum.pendulum import ddpg  # fork A

    agent = ddpg.load_checkpoint(path)
    if isinstance(agent, tuple):  # (agent, meta)
        agent = agent[0]
    return lambda: agent


def _noise(args):
    if args.noise_sigma <= 0 and not args.song:
        return None
    try:
        from applications.pendulum.pendulum import noise  # training noise sources
    except ImportError:
        if args.song:
            raise
        return _Gaussian(args.noise_sigma, args.seed)
    if args.song == "demo":
        return noise.Song.demo(args.noise_sigma)
    if args.song and args.song.endswith(".bin"):
        return noise.Song.from_bin(args.song, args.noise_sigma)
    if args.song:
        return noise.Song.from_audio(args.song, args.noise_sigma)
    return noise.Gaussian(args.noise_sigma, seed=args.seed)


class _Gaussian:
    """Fallback gaussian source (same interface as noise.Gaussian: .sigma, .sample(n))."""

    def __init__(self, sigma: float, seed: int = 0):
        import numpy as np

        self.sigma = float(sigma)
        self._rng = np.random.default_rng(seed)

    def sample(self, n_steps: int):
        return self.sigma * self._rng.standard_normal(n_steps)


def main(argv=None) -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--checkpoint", help="DDPG checkpoint (ddpg.load_checkpoint)")
    source.add_argument("--random-actor", action="store_true", help="untrained random actor")
    source.add_argument("--zero-actor", action="store_true", help="iq = 0 (pendulum just hangs)")
    parser.add_argument("--noise-sigma", type=float, default=0.0, help="gaussian exploration sigma (default off)")
    parser.add_argument("--song", help="song: convert_music.py .bin, an audio file, or 'demo' (replaces gaussian noise, scaled by --noise-sigma)")
    parser.add_argument("--randomize", action="store_true", help="randomised plant parameters per episode")
    parser.add_argument("--http-port", type=int, default=8080)
    parser.add_argument("--no-viewer", action="store_true", help="no browser viewer (DataViewer only)")
    parser.add_argument("--no-dataviewer", action="store_true")
    parser.add_argument("--dataviewer-port", type=int, default=11000)
    parser.add_argument("--catalog-port", type=int, default=11001)
    parser.add_argument("--host", default="0.0.0.0")
    parser.add_argument("--speed", type=float, default=1.0, help="simulation speed relative to real time")
    parser.add_argument("--duration", type=float, help="stop after this many seconds")
    parser.add_argument("--seed", type=int, default=0)
    args = parser.parse_args(argv)

    P = params_mod.load()
    if args.checkpoint:
        provider = _checkpoint_provider(args.checkpoint)
    elif args.random_actor:
        layers = random_layers(P, args.seed)
        provider = lambda: layers  # noqa: E731
    else:
        provider = None
    handle = start(
        P,
        provider,
        noise=_noise(args),
        http_port=None if args.no_viewer else args.http_port,
        dataviewer=not args.no_dataviewer,
        dataviewer_port=args.dataviewer_port,
        catalog_port=args.catalog_port,
        randomize=args.randomize,
        host=args.host,
        seed=args.seed,
        speed=args.speed,
    )
    run_blocking(handle, args.duration)


if __name__ == "__main__":
    main()
