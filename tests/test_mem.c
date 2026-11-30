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

static void test_mem_stats_additive_growth_and_reuse(void)
{
	mem_stats_init(1);
	buff_t buff = { .tag = MEM_FRAME };
	const mem_stats_t *stats = mem_stats_get(MEM_FRAME);

	T_OK(buff_reserve(&buff, 1));
	T_OK(buff_reserve(&buff, 4097));
	T_OK(buff_reserve(&buff, 100));
	T_EQ(stats->alloc_count, 1);
	T_EQ(stats->alloc_bytes, 4096);
	T_EQ(stats->realloc_count, 1);
	T_EQ(stats->realloc_bytes, 4096);
	T_EQ(stats->current_bytes, 8192);
	T_EQ(stats->peak_bytes, 8192);

	buff_free(&buff);
	buff_free(&buff);
	T_EQ(stats->free_count, 1);
	T_EQ(stats->free_bytes, 8192);
	T_EQ(stats->current_bytes, 0);
	T_EQ(buff.tag, MEM_FRAME);

	T_OK(buff_reserve(&buff, 1));
	buff_free(&buff);
	T_EQ(stats->alloc_count, 2);
	T_EQ(stats->alloc_bytes, 8192);
	T_EQ(stats->realloc_count, 1);
	T_EQ(stats->free_count, 2);
	T_EQ(stats->free_bytes, 12288);
	T_EQ(stats->current_bytes, 0);
	T_EQ(stats->peak_bytes, 8192);
	mem_stats_init(0);
}

static void test_mem_stats_peak_combines_live_buffers(void)
{
	mem_stats_init(1);
	buff_t first = { .tag = MEM_SNAPSHOT_TABLE };
	buff_t second = { .tag = MEM_SNAPSHOT_TABLE };
	buff_t frame = { .tag = MEM_FRAME };
	const mem_stats_t *stats = mem_stats_get(MEM_SNAPSHOT_TABLE);

	T_OK(buff_reserve(&first, 1));
	T_OK(buff_reserve(&second, 5000));
	T_OK(buff_reserve(&frame, 1));
	T_EQ(stats->current_bytes, 12288);
	T_EQ(stats->peak_bytes, 12288);
	T_EQ(mem_stats_get(MEM_FRAME)->peak_bytes, 4096);
	buff_free(&first);
	buff_free(&second);
	T_OK(buff_reserve(&first, 16000));
	T_EQ(stats->current_bytes, 16384);
	T_EQ(stats->peak_bytes, 16384);
	buff_free(&first);
	buff_free(&frame);
	T_EQ(stats->alloc_count, 3);
	T_EQ(stats->alloc_bytes, 28672);
	T_EQ(stats->free_bytes, 28672);
	T_EQ(stats->current_bytes, 0);
	mem_stats_init(0);
}

static void test_mem_stats_untagged_is_counted(void)
{
	mem_stats_init(1);
	buff_t buff = { 0 };

	T_OK(buff_reserve(&buff, 1));
	buff_free(&buff);
	const mem_stats_t *stats = mem_stats_get(MEM_UNTAGGED);
	T_EQ(stats->alloc_count, 1);
	T_EQ(stats->free_count, 1);
	T_EQ(stats->alloc_bytes, 4096);
	T_EQ(stats->free_bytes, 4096);
	T_EQ(stats->peak_bytes, 4096);
	mem_stats_init(0);
}

static mem_stats_t reported_total(void)
{
	FILE *out = tmpfile();
	T_CHECK(out != NULL);
	mem_stats_print(out);
	rewind(out);

	mem_stats_t total = { 0 };
	char line[256];
	int found = 0;
	while (fgets(line, sizeof(line), out)) {
		if (strncmp(line, "total ", 6) != 0) {
			continue;
		}
		T_EQ(sscanf(line,
			    "total %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64
			    " %" SCNu64 " %" SCNu64 " %" SCNu64,
			    &total.alloc_count, &total.alloc_bytes,
			    &total.realloc_count, &total.realloc_bytes,
			    &total.free_count, &total.free_bytes,
			    &total.peak_bytes),
		     7);
		found++;
	}
	T_EQ(found, 1);
	T_EQ(fclose(out), 0);
	return total;
}

static void test_mem_stats_total_tracks_simultaneous_peak(void)
{
	mem_stats_init(1);
	buff_t frame = { .tag = MEM_FRAME };
	buff_t keys = { .tag = MEM_SNAPSHOT_KEYS };
	buff_t untagged = { 0 };

	T_OK(buff_reserve(&frame, 1));
	T_OK(buff_reserve(&frame, 5000));
	T_OK(buff_reserve(&frame, 100));
	T_OK(buff_reserve(&keys, 1));
	buff_free(&frame);
	buff_free(&keys);
	buff_free(&keys);
	T_OK(buff_reserve(&untagged, 5000));
	buff_free(&untagged);

	mem_stats_t total = reported_total();
	T_EQ(total.alloc_count, 3);
	T_EQ(total.alloc_bytes, 16384);
	T_EQ(total.realloc_count, 1);
	T_EQ(total.realloc_bytes, 4096);
	T_EQ(total.free_count, 3);
	T_EQ(total.free_bytes, 20480);
	T_EQ(total.peak_bytes, 12288);
	mem_stats_init(0);
}

static void test_mem_stats_total_resets_to_zero(void)
{
	mem_stats_init(1);
	buff_t buff = { .tag = MEM_FRAME };
	T_OK(buff_reserve(&buff, 1));
	buff_free(&buff);
	mem_stats_init(1);

	const mem_stats_t empty = { 0 };
	mem_stats_t total = reported_total();
	T_MEMEQ(&total, &empty, sizeof(empty));
	mem_stats_init(0);
}

static void test_mem_stats_disabled(void)
{
	mem_stats_init(0);
	buff_t buff = { .tag = MEM_FRAME };

	T_OK(buff_reserve(&buff, 1));
	T_OK(buff_reserve(&buff, 5000));
	buff_free(&buff);
	const mem_stats_t empty = { 0 };
	T_MEMEQ(mem_stats_get(MEM_FRAME), &empty, sizeof(empty));
	mem_stats_t total = reported_total();
	T_MEMEQ(&total, &empty, sizeof(empty));
	T_EQ(buff.tag, MEM_FRAME);
}

void mem_suite(void)
{
	T_RUN(test_mem_reserve_grows_by_doubling);
	T_RUN(test_mem_free_zeroes);
	T_RUN(test_mem_append_keeps_nul);
	T_RUN(test_mem_printf_grows);
	T_RUN(test_mem_stats_additive_growth_and_reuse);
	T_RUN(test_mem_stats_peak_combines_live_buffers);
	T_RUN(test_mem_stats_untagged_is_counted);
	T_RUN(test_mem_stats_total_tracks_simultaneous_peak);
	T_RUN(test_mem_stats_total_resets_to_zero);
	T_RUN(test_mem_stats_disabled);
}
