"""Observation vector (CONTRACT.md section 1), identical to uz_pendulum_observe() in the firmware.

obs = [sin theta, cos theta, x/x_scale, x_dot/x_dot_scale, theta_dot/theta_dot_scale, a_prev]
theta = 0 upright, pi hanging, wrapped to (-pi, pi].
"""

from __future__ import annotations

import numpy as np

OBS_DIM = 6


def wrap_angle(theta, xp=np):
    """Wrap to (-pi, pi]."""
    return np.pi - xp.mod(np.pi - theta, 2.0 * np.pi)


def scales(P: dict) -> tuple[float, float, float]:
    o = P["observation"]
    return o["x_scale_m"], o["x_dot_scale_m_per_s"], o["theta_dot_scale_rad_s"]


def observe(x, x_dot, theta, theta_dot, a_prev, P: dict, xp=np):
    """Observation for scalars or arrays (last axis = observation). xp = numpy or jax.numpy."""
    xs, vs, ws = scales(P)
    theta = xp.asarray(theta)
    return xp.stack(
        [
            xp.sin(theta),
            xp.cos(theta),
            xp.asarray(x) / xs,
            xp.asarray(x_dot) / vs,
            xp.asarray(theta_dot) / ws,
            xp.asarray(a_prev) * xp.ones_like(theta),
        ],
        axis=-1,
    ).astype(xp.float32)


def unpack(obs, P: dict, xp=np):
    """Physical quantities (x, x_dot, cos_theta, sin_theta, theta_dot, a_prev) from an observation."""
    xs, vs, ws = scales(P)
    return {
        "sin_theta": obs[..., 0],
        "cos_theta": obs[..., 1],
        "x": obs[..., 2] * xs,
        "x_dot": obs[..., 3] * vs,
        "theta": xp.arctan2(obs[..., 0], obs[..., 1]),
        "theta_dot": obs[..., 4] * ws,
        "a_prev": obs[..., 5],
    }
