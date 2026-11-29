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

void mem_suite(void)
{
	T_RUN(test_mem_reserve_grows_by_doubling);
	T_RUN(test_mem_free_zeroes);
}
