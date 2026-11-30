#include "mem.h"
#include "suites.h"
#include "test.h"

static void test_mem_reserve_grows_by_doubling(void)
{
	buff_t buff = { 0 };

	T_OK(buff_reserve(&buff, 1));
	T_EQ(buff.cap, 4096);
	T_CHECK(buff.data != NULL);

	T_OK(buff_reserve(&buff, 4097));
	T_EQ(buff.cap, 8192);

	char *data = buff.data;
	T_OK(buff_reserve(&buff, 100));
	T_EQ(buff.cap, 8192);
	T_CHECK(buff.data == data);
	buff_free(&buff);
}

static void test_mem_free_zeroes(void)
{
	buff_t buff = { 0 };

	T_OK(buff_reserve(&buff, 10));
	buff.len = 5;
	buff_free(&buff);
	T_CHECK(buff.data == NULL);
	T_EQ(buff.len, 0);
	T_EQ(buff.cap, 0);
}

/* Over reused storage, so a missing NUL shows. */
static void test_mem_append_keeps_nul(void)
{
	buff_t buff = { 0 };

	T_OK(buff_reserve(&buff, 1));
	memset(buff.data, 'z', buff.cap);
	T_OK(buff_append(&buff, "ab", 2));
	T_OK(buff_append(&buff, "c", 1));
	T_EQ(buff.len, 3);
	T_STREQ(buff.data, "abc");
	T_EQ(buff.data[3], '\0');
	buff_free(&buff);
}

/* The first call outgrows the initial 4096 bytes, and the second fits. */
static void test_mem_printf_grows(void)
{
	static char text[5001];
	buff_t buff = { 0 };

	memset(text, 's', 5000);
	T_OK(buff_printf(&buff, "%s!", text));
	T_EQ(buff.len, 5001);
	T_EQ(buff.data[4999], 's');
	T_EQ(buff.data[5000], '!');
	T_EQ(buff.data[5001], '\0');

	T_OK(buff_printf(&buff, "%d", 7));
	T_EQ(buff.len, 5002);
	T_STREQ(buff.data + 4999, "s!7");
	buff_free(&buff);
}

void mem_suite(void)
{
	T_RUN(test_mem_reserve_grows_by_doubling);
	T_RUN(test_mem_free_zeroes);
	T_RUN(test_mem_append_keeps_nul);
	T_RUN(test_mem_printf_grows);
}
