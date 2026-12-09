"""Registry of host learners for train_pt1_live.py (--algorithm)."""

from pmsm_learner import PMSMDDPGLearner, PMSMTD3Learner
from pt1_learner import DDPGLearner, DQNLearner

LEARNERS = {"dqn": DQNLearner, "ddpg": DDPGLearner, "pmsm_ddpg": PMSMDDPGLearner,
            "pmsm_td3": PMSMTD3Learner}
