#pragma once
// Stand-in for the Xilinx PS GPIO driver header in Ceedling tests: only the instance type is needed to parse the facades in src/uz/uz_LED and src/uz/uz_PushButton
#include "xil_types.h"

typedef struct {
    u32 IsReady;
} XGpioPs;
