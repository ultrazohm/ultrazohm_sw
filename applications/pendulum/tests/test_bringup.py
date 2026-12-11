"""bringup.py commands against the fake firmware and the free-swing fit."""

import math

import numpy as np
import pytest

from applications.pendulum import bringup
from applications.pendulum.pendulum import params

P = params.load()


@pytest.mark.parametrize("command", [
    ["check-cart", "--duration", "12"],
    ["check-pendulum", "--duration", "8"],
    ["zero"],
    ["offset", "--duration", "5"],
    ["speed", "--rpm", "100", "--duration", "1"],
    ["home", "--duration", "6"],
    ["catch", "--duration", "1"],
    ["sysid-pendulum", "--duration", "8"],
    ["idle"],
])
def test_commands_pass_on_fake(command, capsys):
    assert bringup.main(["--fake", "--yes", *command]) in (0, None)


def test_free_swing_fit_recovers_parameters():
    m = P["mechanics"]
    J, b = 0.006, 0.01
    omega_n = math.sqrt(m["pendulum_mass_kg"] * m["gravity_m_per_s2"] * m["pendulum_com_m"] / J)
    zeta = b / (2 * J * omega_n)
    t = np.arange(0, 6, 1e-4)
    wd = omega_n * math.sqrt(1 - zeta**2)
    phi = 0.4 * np.exp(-zeta * omega_n * t) * np.cos(wd * t)
    fit = bringup.fit_free_swing(t, math.pi + phi, P)
    assert fit["omega_n_rad_s"] == pytest.approx(omega_n, rel=0.01)
    assert fit["zeta"] == pytest.approx(zeta, rel=0.05)
    assert fit["pendulum_inertia_pivot_kgm2"] == pytest.approx(J, rel=0.03)
    assert fit["pendulum_damping_Nms_per_rad"] == pytest.approx(b, rel=0.08)
