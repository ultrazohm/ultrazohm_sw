"""Reward and termination (CONTRACT.md section 2), used by sim training and train_uz.py.

Operates on (obs_k, a_k, obs_k+1); numpy or jax.numpy via ``xp``::

    upright  = 0.5 * (1 + cos theta')
    centered = exp(-(x'/0.15)^2)
    r = upright * (0.5 + 0.5 * centered) - 0.02 (x'/0.35)^2 - 0.002 (theta_dot'/15)^2 upright - 0.01 a^2
        - w_v (x_dot'/v_max)^2 - w_da (a - a_prev)^2                  (P["reward"], optional)
    terminal (r += -100): |x'| > 0.35 m or |theta_dot'| > 20 rad/s
        or |x_dot'| > x_dot_max, or the cart cannot stop before x_soft braking with brake_decel
        (limits.x_dot_max_m_s / limits.brake_decel_m_s2, optional)
    truncation at the episode length (no terminal flag, bootstrapped)
"""

from __future__ import annotations

import numpy as np

from .obs import unpack

CENTER_WIDTH_M = 0.15


def stopping_overrun(x, x_dot, P: dict, xp=np):
    """True where the cart moving outwards cannot stop inside x_soft with the braking deceleration."""
    a_brake = P["limits"].get("brake_decel_m_s2")
    if not a_brake:
        return xp.zeros_like(x, dtype=bool)
    outward = x * x_dot > 0.0
    return outward & (xp.abs(x) + x_dot * x_dot / (2.0 * a_brake) > P["limits"]["x_soft_m"])


def speed_terminal(x, x_dot, P: dict, xp=np):
    v_max = P["limits"].get("x_dot_max_m_s")
    over = xp.abs(x_dot) > v_max if v_max else xp.zeros_like(x, dtype=bool)
    return over | stopping_overrun(x, x_dot, P, xp)


def terminal(obs_next, P: dict, xp=np):
    q = unpack(obs_next, P, xp)
    lim = P["limits"]
    return (
        (xp.abs(q["x"]) > lim["x_soft_m"])
        | (xp.abs(q["theta_dot"]) > lim["theta_dot_max_rad_s"])
        | speed_terminal(q["x"], q["x_dot"], P, xp)
    )


def reward(obs, action, obs_next, P: dict, xp=np):
    """Return (reward, terminal) for one or a batch of transitions. action shape (..., 1) or (...)."""
    q = unpack(obs_next, P, xp)
    a = xp.asarray(action)
    if a.ndim == obs_next.ndim:
        a = a[..., 0]
    xs = P["observation"]["x_scale_m"]
    ws = P["observation"]["theta_dot_scale_rad_s"]
    upright = 0.5 * (1.0 + q["cos_theta"])
    centered = xp.exp(-((q["x"] / CENTER_WIDTH_M) ** 2))
    r = (
        upright * (0.5 + 0.5 * centered)
        - 0.02 * (q["x"] / xs) ** 2
        - 0.002 * (q["theta_dot"] / ws) ** 2 * upright
        - 0.01 * a**2
    )
    w = P.get("reward", {})
    if w.get("speed_weight"):
        v_ref = P["limits"].get("x_dot_max_m_s") or P["observation"]["x_dot_scale_m_per_s"]
        r = r - w["speed_weight"] * (q["x_dot"] / v_ref) ** 2
    if w.get("action_rate_weight"):
        r = r - w["action_rate_weight"] * (a - unpack(obs, P, xp)["a_prev"]) ** 2
    done = terminal(obs_next, P, xp)
    r = r + xp.where(done, P["episode"]["terminal_penalty"], 0.0)
    return r.astype(xp.float32), done
