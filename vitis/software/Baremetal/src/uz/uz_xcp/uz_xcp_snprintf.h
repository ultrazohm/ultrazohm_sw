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
#ifndef UZ_XCP_SNPRINTF_H
#define UZ_XCP_SNPRINTF_H

/**
 * @file uz_xcp_snprintf.h
 * @brief A small snprintf() for the XCPlite engine on the R5 (part of uz_xcp).
 * The C library's printf family would bring its stdio, which allocates its
 * buffers with malloc. The engine calls this function through SNPRINTF
 * (xcplib_r5_cfg.h) for two names: an event instance ("%s_%u") and the A2L
 * file ("%s.a2l").
 */

#include <stddef.h>

/**
 * @brief Writes the formatted text into dest, like snprintf(), but knows only
 * the conversions %s, %u, %d and %%. Any other conversion is copied as text
 * and takes no argument. The text is cut to size - 1 characters and is always
 * terminated.
 *
 * @param dest Destination with room for size bytes, not NULL
 * @param size Size of dest in bytes, at least 1
 * @param format Format string, not NULL
 * @return Length of the complete text without the terminating zero, as snprintf()
 */
int uz_xcp_snprintf(char *dest, size_t size, const char *format, ...);

#endif /* UZ_XCP_SNPRINTF_H */
