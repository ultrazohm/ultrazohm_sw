"""Registry of host learners for train_pt1_live.py (--algorithm)."""

from pmsm_learner import PMSMDDPGLearner, PMSMTD3Learner
from pt1_learner import DDPGLearner, DQNLearner

LEARNERS = {"dqn": DQNLearner, "ddpg": DDPGLearner, "pmsm_ddpg": PMSMDDPGLearner,
            "pmsm_td3": PMSMTD3Learner}
BACKENDS = ("torch", "jax")


def learner_class(algorithm, backend="torch"):
    """Learner of --algorithm for --backend. JAX is imported only when it is selected, so
    the PyTorch learners run on a machine without it."""
    if backend == "torch":
        return LEARNERS[algorithm]
    if backend != "jax":
        raise ValueError(f"Unknown backend {backend!r}")
    import pmsm_learner_jax

    learners = {"pmsm_ddpg": pmsm_learner_jax.PMSMDDPGLearner,
                "pmsm_td3": pmsm_learner_jax.PMSMTD3Learner}
    if algorithm not in learners:
        raise ValueError(f"{algorithm} has no JAX learner")
    return learners[algorithm]
