#!/bin/bash
# Builds the two simulator binaries from the firmware sources of this checkout:
#   libsim.so  device simulator core for sim_server.py (real ultrazohm_cli in the loop)
#   sil        stdin/stdout harness for train_sil.py (direct, no CLI, no recording)
# The firmware modules are compiled in their unit-test configuration (-DTEST), which
# needs CException (copied here from the Ceedling vendor directory).
set -e
TOOLS="$(cd "$(dirname "$0")" && pwd)"
B="$TOOLS/../../../vitis/software/Baremetal"
E="$B/src/uz/uz_exported_actor"
SOURCES="$E/examples/uz_actor_pmsm_replay.c $E/examples/uz_actor_pmsm_example.c $E/examples/uz_actor_pt1_replay.c
  $E/examples/uz_actor_pt1_example.c $E/uz_exported_actor.c $E/examples/pt1_dqn/pt1_dqn_config.c
  $E/examples/pt1_ddpg/pt1_ddpg_config.c $E/examples/pmsm_ddpg/pmsm_ddpg_config.c
  $B/src/uz/uz_nn/uz_nn.c $B/src/uz/uz_nn/uz_nn_layer.c $B/src/uz/uz_nn/uz_nn_activation_functions.c
  $B/src/uz/uz_matrix/uz_matrix.c $B/src/uz/uz_pmsm_swmodel/uz_pmsm_swmodel.c
  $B/src/uz/uz_PMSM_config/uz_PMSM_config.c $B/src/uz/uz_integrator/uz_integrator.c
  $B/src/uz/uz_inclined_sine_jerk_free/uz_inclined_sine_jerk_free.c $TOOLS/CException.c"
INCLUDES="-I$E -I$E/examples -I$E/examples/pmsm_ddpg -I$B/src/uz/uz_pmsm_swmodel -I$B/src/include
  -I$B/../shared -I$TOOLS -I$B/test/support -I$B/src/uz"
gcc -O2 -fPIC -shared -DTEST -Wall -Wextra -o "$TOOLS/libsim.so" "$TOOLS/sim_shim.c" $SOURCES $INCLUDES -lm
gcc -O2 -DTEST -Wall -Wextra -o "$TOOLS/sil" "$TOOLS/sil_main.c" $SOURCES $INCLUDES -lm
echo "built $TOOLS/libsim.so and $TOOLS/sil"
