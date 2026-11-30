#ifdef TEST

#include "unity.h"
#include <stdint.h>
#include <stddef.h>
#include "uz_xcp_snprintf.h"
#include "test_assert_with_exception.h"

void setUp(void)
{
}

void tearDown(void)
{
}

void test_uz_xcp_snprintf_writes_an_event_instance_name(void)
{
    char text[16];

    const int length = uz_xcp_snprintf(text, sizeof(text), "%s_%u", "daq_1ms", 3U);

    TEST_ASSERT_EQUAL_STRING("daq_1ms_3", text);
    TEST_ASSERT_EQUAL_INT(9, length);
}

void test_uz_xcp_snprintf_writes_the_a2l_file_name(void)
{
    char text[16];

    const int length = uz_xcp_snprintf(text, sizeof(text), "%s.a2l", "uz");

    TEST_ASSERT_EQUAL_STRING("uz.a2l", text);
    TEST_ASSERT_EQUAL_INT(6, length);
}

void test_uz_xcp_snprintf_writes_the_http_link_of_the_engine(void)
{
    char text[64];

    (void)uz_xcp_snprintf(text, sizeof(text), "http://%u.%u.%u.%u:%u/file/%s.a2l", 192U, 168U, 1U, 233U, 8080U, "uz");

    TEST_ASSERT_EQUAL_STRING("http://192.168.1.233:8080/file/uz.a2l", text);
}

void test_uz_xcp_snprintf_writes_zero_and_the_largest_unsigned(void)
{
    char text[32];

    (void)uz_xcp_snprintf(text, sizeof(text), "%u %u", 0U, 4294967295U);

    TEST_ASSERT_EQUAL_STRING("0 4294967295", text);
}

void test_uz_xcp_snprintf_writes_signed_values(void)
{
    char text[40];

    (void)uz_xcp_snprintf(text, sizeof(text), "%d %d %d %d", -12, 0, 2147483647, (-2147483647 - 1));

    TEST_ASSERT_EQUAL_STRING("-12 0 2147483647 -2147483648", text);
}

void test_uz_xcp_snprintf_cuts_the_text_and_returns_the_full_length(void)
{
    char text[5] = {'x', 'x', 'x', 'x', 'x'};

    const int length = uz_xcp_snprintf(text, sizeof(text), "%s_%u", "daq_1ms", 3U);

    TEST_ASSERT_EQUAL_STRING("daq_", text);
    TEST_ASSERT_EQUAL_INT(9, length);
}

void test_uz_xcp_snprintf_with_size_one_writes_only_the_termination(void)
{
    char text[1] = {'x'};

    const int length = uz_xcp_snprintf(text, sizeof(text), "%u", 42U);

    TEST_ASSERT_EQUAL_CHAR('\0', text[0]);
    TEST_ASSERT_EQUAL_INT(2, length);
}

void test_uz_xcp_snprintf_writes_percent_and_copies_other_conversions(void)
{
    char text[16];

    const int length = uz_xcp_snprintf(text, sizeof(text), "100%% %x %");

    TEST_ASSERT_EQUAL_STRING("100% %x %", text);
    TEST_ASSERT_EQUAL_INT(9, length);
}

void test_uz_xcp_snprintf_writes_a_null_string_as_null(void)
{
    char text[16];

    (void)uz_xcp_snprintf(text, sizeof(text), "<%s>", (const char *)NULL);

    TEST_ASSERT_EQUAL_STRING("<(null)>", text);
}

void test_uz_xcp_snprintf_asserts_on_a_null_destination(void)
{
    TEST_ASSERT_FAIL_ASSERT((void)uz_xcp_snprintf(NULL, 4U, "%u", 1U));
}

void test_uz_xcp_snprintf_asserts_on_a_null_format(void)
{
    char text[4];
    TEST_ASSERT_FAIL_ASSERT((void)uz_xcp_snprintf(text, sizeof(text), NULL));
}

void test_uz_xcp_snprintf_asserts_on_size_zero(void)
{
    char text[4];
    TEST_ASSERT_FAIL_ASSERT((void)uz_xcp_snprintf(text, 0U, "%u", 1U));
}

#endif // TEST
