#ifndef PMSM_CONTROL_H
#define PMSM_CONTROL_H

#include "pmsm_control_config.h"
#include "../globalData.h"

void pmsm_control_init(DS_Data *data);
void pmsm_control_step(DS_Data *data);
void pmsm_control_stop(DS_Data *data);

#endif
