/******************************************************************************
 * Copyright 2026 Eyke Aufderheide
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 ******************************************************************************/
#ifndef UZ_SHARED_HAL_H
#define UZ_SHARED_HAL_H

/**
 * @file uz_shared_HAL.h
 * @brief uz_HAL.h (uz_assert, uz_printf) for the code in the shared folder.
 * Both applications compile that code, and each one has its own uz_HAL.h;
 * this header takes the one of the application that is being built. The unit
 * tests build the shared code with the Baremetal application.
 */

#if defined(ARMR5) || defined(TEST)
#include "../Baremetal/src/uz/uz_HAL.h"
#else
#include "../FreeRTOS/uz/uz_HAL.h"
#endif

#endif /* UZ_SHARED_HAL_H */
