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
#include "uz_xcp_snprintf.h"
#include "uz_logging_path.h"
#if UZ_XCP_ENABLE
#include <stdarg.h>
#include <stdint.h>
#include "../uz_HAL.h"

#define UZ_XCP_SNPRINTF_MAX_DIGITS 10U /* 4294967295 */

typedef struct
{
    char *dest;
    size_t size;
    size_t length; /* of the complete text, also beyond size */
} uz_xcp_snprintf_text_t;

static void uz_xcp_snprintf_put(uz_xcp_snprintf_text_t *text, char character);
static void uz_xcp_snprintf_put_string(uz_xcp_snprintf_text_t *text, const char *string);
static void uz_xcp_snprintf_put_unsigned(uz_xcp_snprintf_text_t *text, uint32_t value);
static void uz_xcp_snprintf_put_signed(uz_xcp_snprintf_text_t *text, int32_t value);

// cppcheck-suppress misra-c2012-17.1 //. variadic like the snprintf() it replaces, the engine calls it through SNPRINTF
int uz_xcp_snprintf(char *dest, size_t size, const char *format, ...)
{
    uz_assert_not_NULL(dest);
    uz_assert_not_NULL(format);
    uz_assert(size > 0U);
    uz_xcp_snprintf_text_t text = {.dest = dest, .size = size, .length = 0U};
    va_list args;
    va_start(args, format);
    size_t i = 0U;
    while (format[i] != '\0')
    {
        const char conversion = (format[i] == '%') ? format[i + 1U] : '\0';
        if (conversion == 's')
        {
            uz_xcp_snprintf_put_string(&text, va_arg(args, const char *));
            i += 2U;
        }
        else if (conversion == 'u')
        {
            uz_xcp_snprintf_put_unsigned(&text, (uint32_t)va_arg(args, unsigned int));
            i += 2U;
        }
        else if (conversion == 'd')
        {
            uz_xcp_snprintf_put_signed(&text, (int32_t)va_arg(args, int));
            i += 2U;
        }
        else if (conversion == '%')
        {
            uz_xcp_snprintf_put(&text, '%');
            i += 2U;
        }
        else
        {
            uz_xcp_snprintf_put(&text, format[i]);
            i++;
        }
    }
    va_end(args);
    dest[(text.length < size) ? text.length : (size - 1U)] = '\0';
    return ((int)text.length);
}

static void uz_xcp_snprintf_put(uz_xcp_snprintf_text_t *text, char character)
{
    if ((text->length + 1U) < text->size)
    {
        text->dest[text->length] = character;
    }
    text->length++;
}

static void uz_xcp_snprintf_put_string(uz_xcp_snprintf_text_t *text, const char *string)
{
    const char *const shown = (string != NULL) ? string : "(null)";
    for (size_t i = 0U; shown[i] != '\0'; i++)
    {
        uz_xcp_snprintf_put(text, shown[i]);
    }
}

static void uz_xcp_snprintf_put_unsigned(uz_xcp_snprintf_text_t *text, uint32_t value)
{
    char digits[UZ_XCP_SNPRINTF_MAX_DIGITS] = {0};
    uint32_t count = 0U;
    uint32_t rest = value;
    do
    {
        digits[count] = (char)((uint32_t)'0' + (rest % 10U));
        count++;
        rest = rest / 10U;
    } while (rest != 0U);
    while (count > 0U)
    {
        count--;
        uz_xcp_snprintf_put(text, digits[count]);
    }
}

static void uz_xcp_snprintf_put_signed(uz_xcp_snprintf_text_t *text, int32_t value)
{
    if (value < 0)
    {
        uz_xcp_snprintf_put(text, '-');
        uz_xcp_snprintf_put_unsigned(text, 0U - (uint32_t)value);
    }
    else
    {
        uz_xcp_snprintf_put_unsigned(text, (uint32_t)value);
    }
}
#endif /* UZ_XCP_ENABLE */
