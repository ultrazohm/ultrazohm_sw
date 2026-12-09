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
  $B/src/uz/uz_inclined_sine_jerk_free/uz_inclined_sine_jerk_free.c
  $B/src/uz/uz_music_player/uz_music_player.c $B/src/uz/uz_music_player/uz_music_song_catalog.c
  $B/src/uz/uz_block_transfer/uz_block_transfer.c $E/examples/uz_actor_block_targets.c $TOOLS/CException.c"
INCLUDES="-I$E -I$E/examples -I$E/examples/pmsm_ddpg -I$B/src/uz/uz_pmsm_swmodel -I$B/src/include
  -I$B/../shared -I$TOOLS -I$B/test/support -I$B/src/uz -I$B/src/uz/uz_block_transfer"
# Songs of the music player, if applications/pt1/music/convert_music.py has generated them.
MUSIC=""
if [ -f "$B/src/uz/uz_music_player/uz_music_song_data.S" ]; then
  MUSIC="-DUZ_MUSIC_SONGS_GENERATED=1U $B/src/uz/uz_music_player/uz_music_song_data.S"
fi
# Built beside the target and renamed, so that simulators that are running keep their library.
gcc -O2 -fPIC -shared -DTEST $MUSIC -Wall -Wextra -o "$TOOLS/libsim.so.new" "$TOOLS/sim_shim.c" $SOURCES $INCLUDES -lm
mv "$TOOLS/libsim.so.new" "$TOOLS/libsim.so"
gcc -O2 -DTEST $MUSIC -Wall -Wextra -o "$TOOLS/sil.new" "$TOOLS/sil_main.c" $SOURCES $INCLUDES -lm
mv "$TOOLS/sil.new" "$TOOLS/sil"
echo "built $TOOLS/libsim.so and $TOOLS/sil"
