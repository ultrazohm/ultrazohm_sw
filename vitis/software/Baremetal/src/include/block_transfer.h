#pragma once

/**
 * @brief Sets up the R5 side of the block transfer from the host (uz_block_transfer): request and reply in the
 * shared OCM, the data area in the DDR and the targets of the RL actors. Call it once before the background loop.
 */
void block_transfer_init(void);

/**
 * @brief Answers a request of the A53, if there is one. Call it in the background loop, not in the control
 * interrupt: checking a large block takes long.
 */
void block_transfer_step(void);
