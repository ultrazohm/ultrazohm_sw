"""Plant parameters (domain randomisation) and the plain-MuJoCo plant (CONTRACT.md section 8).

The MuJoCo model is ../model/cartpole.xml. Randomised quantities are written into model fields
(body masses / inertia, dof damping / frictionloss / armature) followed by ``mj_setConst`` so that
derived constants (subtree masses, inverse weights of the friction constraints) stay consistent.
The MJX environment builds its per-environment models from exactly these CPU models
(``model_fields``), so CpuPlant and the MJX fast path share one parameterisation.

Drive: phase current iq follows iq_ref with a first-order lag (tau = current-loop time constant),
belt force F = kt * iq * 2 / d into actuator "drive". An optional actuation delay holds the previous
agent command for ``delay_substeps`` physics steps at the start of an agent step.
"""

from __future__ import annotations

import dataclasses
import math

import mujoco
import numpy as np

from . import params as params_mod
from .obs import wrap_angle

# Model fields that depend on PlantParams (after mj_setConst). The MJX environment stacks these.
VARYING_FIELDS = (
    "body_mass",
    "body_ipos",
    "body_inertia",
    "body_subtreemass",
    "body_invweight0",
    "dof_armature",
    "dof_damping",
    "dof_frictionloss",
    "dof_invweight0",
)


@dataclasses.dataclass
class PlantParams:
    cart_mass: float
    extra_mass: float  # reflected motor + belt/pulley mass, armature of the cart joint
    cart_viscous: float
    cart_coulomb: float
    pend_mass: float
    pend_com: float
    pend_inertia_com: float
    pend_damping: float
    pend_coulomb: float
    kt: float
    tau_i: float
    delay_substeps: int = 0

    @classmethod
    def nominal(cls, P: dict) -> "PlantParams":
        m = P["mechanics"]
        mass, com = m["pendulum_mass_kg"], m["pendulum_com_m"]
        return cls(
            cart_mass=m["cart_mass_kg"],
            extra_mass=m["reflected_drive_mass_kg"],
            cart_viscous=m["cart_viscous_Ns_per_m"],
            cart_coulomb=m["cart_coulomb_N"],
            pend_mass=mass,
            pend_com=com,
            pend_inertia_com=m["pendulum_inertia_pivot_kgm2"] - mass * com**2,
            pend_damping=m["pendulum_damping_Nms_per_rad"],
            pend_coulomb=m["pendulum_coulomb_Nm"],
            kt=P["motor"]["kt_Nm_per_A"],
            tau_i=P["motor"]["current_loop_tau_s"],
            delay_substeps=0,
        )

    @classmethod
    def sample(cls, P: dict, rng: np.random.Generator, scale: float = 1.0) -> "PlantParams":
        """Domain randomisation. ``scale`` in [0, 1] shrinks every range towards the nominal value."""
        n = cls.nominal(P)

        def around(value, rel):
            return value * (1.0 + scale * rng.uniform(-rel, rel))

        def between(nominal, low, high, log=False):
            lo = nominal + scale * (low - nominal)
            hi = nominal + scale * (high - nominal)
            if log and lo > 0:
                return float(math.exp(rng.uniform(math.log(lo), math.log(hi))))
            return float(rng.uniform(lo, hi))

        mass_scale = 1.0 + scale * rng.uniform(-0.05, 0.05)
        com_scale = 1.0 + scale * rng.uniform(-0.05, 0.05)
        return cls(
            cart_mass=around(n.cart_mass, 0.20),
            extra_mass=n.extra_mass + between(0.0, 0.0, 1.0),
            cart_viscous=between(n.cart_viscous, 1.0, 15.0, log=True),
            cart_coulomb=between(n.cart_coulomb, 1.0, 6.0, log=True),
            pend_mass=n.pend_mass * mass_scale,
            pend_com=n.pend_com * com_scale,
            pend_inertia_com=n.pend_inertia_com * mass_scale * com_scale**2,
            pend_damping=between(n.pend_damping, 0.0005, 0.005, log=True),
            pend_coulomb=between(n.pend_coulomb, 0.0, 0.005),
            kt=around(n.kt, 0.40),
            tau_i=between(n.tau_i, 0.0003, 0.002),
            delay_substeps=int(rng.integers(0, int(round(scale * 3)) + 1)),
        )

    def as_dict(self) -> dict:
        return dataclasses.asdict(self)


def load_model(path=None) -> mujoco.MjModel:
    return mujoco.MjModel.from_xml_path(str(path or params_mod.MODEL_PATH))


def apply_params(model: mujoco.MjModel, pp: PlantParams) -> mujoco.MjModel:
    """Write PlantParams into model fields (in place) and recompute derived constants."""
    cart = model.body("cart").id
    pole = model.body("pole").id
    jc = model.joint("cart").dofadr[0]
    jp = model.joint("pole").dofadr[0]
    model.body_mass[cart] = pp.cart_mass
    model.body_mass[pole] = pp.pend_mass
    model.body_ipos[pole] = [0.0, 0.0, pp.pend_com]
    model.body_inertia[pole] = [pp.pend_inertia_com, pp.pend_inertia_com, 1e-5]
    model.dof_armature[jc] = pp.extra_mass
    model.dof_damping[jc] = pp.cart_viscous
    model.dof_frictionloss[jc] = pp.cart_coulomb
    model.dof_damping[jp] = pp.pend_damping
    model.dof_frictionloss[jp] = pp.pend_coulomb
    data = mujoco.MjData(model)
    mujoco.mj_setConst(model, data)
    return model


def model_fields(model: mujoco.MjModel) -> dict[str, np.ndarray]:
    return {name: np.array(getattr(model, name)) for name in VARYING_FIELDS}


def current_alpha(dt: float, tau: float) -> float:
    """Exact discretisation of the first-order current loop for step dt."""
    return 1.0 - math.exp(-dt / max(tau, 1e-6))


class CpuPlant:
    """Plain-MuJoCo plant with the drive model; ``model``/``data`` are exposed for viewers."""

    def __init__(self, P: dict, pp: PlantParams | None = None, model_path=None):
        self.P = P
        self.model = load_model(model_path)
        self.data = mujoco.MjData(self.model)
        self.dt = float(self.model.opt.timestep)
        t = P["timing"]
        self.substeps = int(t["physics_substeps"])
        self.isr_dt = 1.0 / t["isr_hz"]
        self.isr_per_physics = int(round(self.dt / self.isr_dt))
        self.d = P["mechanics"]["pulley_diameter_m"]
        self.i_max = P["motor"]["I_max_A"]
        self.set_params(pp or PlantParams.nominal(P))
        self.reset()

    def set_params(self, pp: PlantParams) -> None:
        self.pp = pp
        apply_params(self.model, pp)
        self.alpha = current_alpha(self.dt, pp.tau_i)
        self.alpha_isr = current_alpha(self.isr_dt, pp.tau_i)

    def reset(self, x: float = 0.0, theta: float = math.pi, x_dot: float = 0.0, theta_dot: float = 0.0) -> None:
        mujoco.mj_resetData(self.model, self.data)
        self.data.qpos[:] = [x, theta]
        self.data.qvel[:] = [x_dot, theta_dot]
        mujoco.mj_forward(self.model, self.data)
        self.iq = 0.0
        self.prev_cmd = 0.0
        self._isr_count = 0

    def _force(self) -> float:
        return self.pp.kt * self.iq * 2.0 / self.d

    def _physics_step(self) -> None:
        self.data.ctrl[0] = self._force()
        mujoco.mj_step(self.model, self.data)

    def step_agent(self, iq_ref: float) -> None:
        """One agent step (10 ms) = ``substeps`` physics steps of 1 ms, incl. current lag and delay."""
        cmd = float(np.clip(iq_ref, -self.i_max, self.i_max))
        for k in range(self.substeps):
            target = self.prev_cmd if k < self.pp.delay_substeps else cmd
            self.iq += self.alpha * (target - self.iq)
            self._physics_step()
        self.prev_cmd = cmd

    def step_isr(self, iq_ref: float) -> None:
        """One ISR step (0.1 ms): current lag at ISR rate, physics every ``isr_per_physics`` ISRs."""
        cmd = float(np.clip(iq_ref, -self.i_max, self.i_max))
        self.iq += self.alpha_isr * (cmd - self.iq)
        self._isr_count += 1
        if self._isr_count % self.isr_per_physics == 0:
            self._physics_step()
        self.prev_cmd = cmd

    def state(self) -> tuple[float, float, float, float]:
        q, v = self.data.qpos, self.data.qvel
        return float(q[0]), float(v[0]), float(wrap_angle(q[1])), float(v[1])

    @property
    def time(self) -> float:
        return float(self.data.time)
