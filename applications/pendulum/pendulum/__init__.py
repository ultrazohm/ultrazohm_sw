"""Pendulum-on-cart swing-up: simulation, JAX DDPG and export for the UltraZohm.

Modules (see ../CONTRACT.md):

* params   -- pendulum_params.json (single source of truth)
* obs      -- observation vector, identical to the firmware
* reward   -- reward and termination (host only)
* plant    -- PlantParams (domain randomisation) and CpuPlant (plain MuJoCo)
* mjx_env  -- vectorised MJX environment and on-device rollouts (fast mode)
* ddpg     -- JAX DDPG learner, replay buffer, checkpoints
* noise    -- gaussian and song exploration noise
* export   -- uz_nn CSVs and block-transfer payload of the actor
"""
