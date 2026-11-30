#include <errno.h>
#include <stdalign.h>
#include <stddef.h>
#include <stdint.h>

#include "mem.h"
#include "suites.h"
#include "test.h"

static void test_mem_new_initializes(void)
{
	buff_t *buff = t_buff_new(MEM_FRAME, 100);

	T_EQ(buff->tag, MEM_FRAME);
	T_EQ(buff->len, 0);
	T_EQ(buff->cap, 100);
	T_EQ((uintptr_t)buff->data % alignof(max_align_t), 0);
	buff_free(buff);

	buff = t_buff_new(MEM_SNAPSHOT_KEYS, 0);
	T_EQ(buff->tag, MEM_SNAPSHOT_KEYS);
	T_EQ(buff->len, 0);
	T_EQ(buff->cap, 0);
	buff_free(buff);
}

static void test_mem_reserve_grows_by_doubling(void)
{
	buff_t *buff = t_buff_new(MEM_FRAME, 0);

	T_OK(buff_reserve(&buff, 1));
	T_EQ(buff->cap, 4096);

	memcpy(buff->data, "abc", 4);
	buff->len = 3;
	T_OK(buff_reserve(&buff, 4097));
	T_EQ(buff->cap, 8192);
	T_EQ(buff->len, 3);
	T_EQ(buff->tag, MEM_FRAME);
	T_STREQ(buff->data, "abc");

	const buff_t *grown = buff;
	T_OK(buff_reserve(&buff, 100));
	T_EQ(buff->cap, 8192);
	T_CHECK(buff == grown);
	buff_free(buff);
}

/* Doubling starts from the capacity buff_new was given. */
static void test_mem_reserve_doubles_initial_cap(void)
{
	buff_t *buff = t_buff_new(MEM_UNTAGGED, 100);

	T_OK(buff_reserve(&buff, 101));
	T_EQ(buff->cap, 200);
	T_OK(buff_reserve(&buff, 1000));
	T_EQ(buff->cap, 1600);
	buff_free(buff);
}

/* A capacity len and cap can't hold fails without allocating or counting. */
static void test_mem_rejects_oversize(void)
{
	mem_stats_init(1);
	T_CHECK(buff_new(MEM_FRAME, BUFF_MAX_CAP + 1) == NULL);
	T_CHECK(buff_new(MEM_FRAME, SIZE_MAX) == NULL);

	buff_t *buff = t_buff_new(MEM_FRAME, 10);
	const buff_t *before = buff;
	T_ERR(buff_reserve(&buff, BUFF_MAX_CAP + 1), ENOMEM);
	T_ERR(buff_reserve(&buff, SIZE_MAX), ENOMEM);
	T_CHECK(buff == before);
	T_EQ(buff->cap, 10);

	const mem_stats_t *stats = mem_stats_get(MEM_FRAME);
	T_EQ(stats->alloc_count, 1);
	T_EQ(stats->realloc_count, 0);
	T_EQ(stats->current_bytes, 10);
	buff_free(buff);
	mem_stats_init(0);
}

static void test_mem_free_accepts_null(void)
{
	mem_stats_init(1);
	buff_free(NULL);

	const mem_stats_t empty = { 0 };
	T_MEMEQ(mem_stats_get(MEM_UNTAGGED), &empty, sizeof(empty));
	mem_stats_init(0);
}

/* Over reused storage, so a missing NUL shows. */
static void test_mem_append_keeps_nul(void)
{
	buff_t *buff = t_buff_new(MEM_UNTAGGED, 1);

	memset(buff->data, 'z', buff->cap);
	T_OK(buff_append(&buff, "ab", 2));
	memset(buff->data + buff->len, 'z', buff->cap - buff->len);
	T_OK(buff_append(&buff, "c", 1));
	T_EQ(buff->len, 3);
	T_STREQ(buff->data, "abc");
	T_EQ(buff->data[3], '\0');
	buff_free(buff);
}

/* The first call outgrows the initial 4096 bytes, and the second fits. */
static void test_mem_printf_grows(void)
{
	static char text[5001];
	buff_t *buff = t_buff_new(MEM_UNTAGGED, BUFF_DEFAULT_CAP);

	memset(text, 's', 5000);
	T_OK(buff_printf(&buff, "%s!", text));
	T_EQ(buff->len, 5001);
	T_EQ(buff->data[4999], 's');
	T_EQ(buff->data[5000], '!');
	T_EQ(buff->data[5001], '\0');

	T_OK(buff_printf(&buff, "%d", 7));
	T_EQ(buff->len, 5002);
	T_STREQ(buff->data + 4999, "s!7");
	buff_free(buff);
}

/* buff_new counts an allocation of its capacity, even an empty one, and each
 * growth after it counts as a reallocation. */
static void test_mem_stats_new_growth_and_free(void)
{
	mem_stats_init(1);
	const mem_stats_t *stats = mem_stats_get(MEM_FRAME);
	buff_t *buff = t_buff_new(MEM_FRAME, 4096);

	T_OK(buff_reserve(&buff, 4097));
	T_OK(buff_reserve(&buff, 100));
	T_EQ(stats->alloc_count, 1);
	T_EQ(stats->alloc_bytes, 4096);
	T_EQ(stats->realloc_count, 1);
	T_EQ(stats->realloc_bytes, 4096);
	T_EQ(stats->current_bytes, 8192);
	T_EQ(stats->peak_bytes, 8192);

	buff_free(buff);
	T_EQ(stats->free_count, 1);
	T_EQ(stats->free_bytes, 8192);
	T_EQ(stats->current_bytes, 0);

	buff = t_buff_new(MEM_FRAME, 0);
	T_EQ(stats->alloc_count, 2);
	T_EQ(stats->alloc_bytes, 4096);
	T_OK(buff_reserve(&buff, 1));
	buff_free(buff);
	T_EQ(stats->realloc_count, 2);
	T_EQ(stats->realloc_bytes, 8192);
	T_EQ(stats->free_count, 2);
	T_EQ(stats->free_bytes, 12288);
	T_EQ(stats->current_bytes, 0);
	T_EQ(stats->peak_bytes, 8192);
	mem_stats_init(0);
}

static void test_mem_stats_peak_combines_live_buffers(void)
{
	mem_stats_init(1);
	buff_t *first = t_buff_new(MEM_SNAPSHOT_TABLE, 4096);
	buff_t *second = t_buff_new(MEM_SNAPSHOT_TABLE, 4096);
	buff_t *frame = t_buff_new(MEM_FRAME, 4096);
	const mem_stats_t *stats = mem_stats_get(MEM_SNAPSHOT_TABLE);

	T_OK(buff_reserve(&second, 5000));
	T_EQ(stats->current_bytes, 12288);
	T_EQ(stats->peak_bytes, 12288);
	T_EQ(mem_stats_get(MEM_FRAME)->peak_bytes, 4096);
	buff_free(first);
	buff_free(second);
	first = t_buff_new(MEM_SNAPSHOT_TABLE, 16384);
	T_EQ(stats->current_bytes, 16384);
	T_EQ(stats->peak_bytes, 16384);
	buff_free(first);
	buff_free(frame);
	T_EQ(stats->alloc_count, 3);
	T_EQ(stats->alloc_bytes, 24576);
	T_EQ(stats->realloc_bytes, 4096);
	T_EQ(stats->free_bytes, 28672);
	T_EQ(stats->current_bytes, 0);
	mem_stats_init(0);
}

static void test_mem_stats_untagged_is_counted(void)
{
	mem_stats_init(1);
	buff_t *buff = t_buff_new(MEM_UNTAGGED, 4096);

	buff_free(buff);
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
	buff_t *frame = t_buff_new(MEM_FRAME, 4096);

	T_OK(buff_reserve(&frame, 5000));
	T_OK(buff_reserve(&frame, 100));
	buff_t *keys = t_buff_new(MEM_SNAPSHOT_KEYS, 4096);
	buff_free(frame);
	buff_free(keys);
	buff_t *untagged = t_buff_new(MEM_UNTAGGED, 8192);
	buff_free(untagged);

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
	buff_free(t_buff_new(MEM_FRAME, 4096));
	mem_stats_init(1);

	const mem_stats_t empty = { 0 };
	mem_stats_t total = reported_total();
	T_MEMEQ(&total, &empty, sizeof(empty));
	mem_stats_init(0);
}

static void test_mem_stats_disabled(void)
{
	mem_stats_init(0);
	buff_t *buff = t_buff_new(MEM_FRAME, 4096);

	T_OK(buff_reserve(&buff, 5000));
	buff_free(buff);
	const mem_stats_t empty = { 0 };
	T_MEMEQ(mem_stats_get(MEM_FRAME), &empty, sizeof(empty));
	mem_stats_t total = reported_total();
	T_MEMEQ(&total, &empty, sizeof(empty));
}

void mem_suite(void)
{
	T_RUN(test_mem_new_initializes);
	T_RUN(test_mem_reserve_grows_by_doubling);
	T_RUN(test_mem_reserve_doubles_initial_cap);
	T_RUN(test_mem_rejects_oversize);
	T_RUN(test_mem_free_accepts_null);
	T_RUN(test_mem_append_keeps_nul);
	T_RUN(test_mem_printf_grows);
	T_RUN(test_mem_stats_new_growth_and_free);
	T_RUN(test_mem_stats_peak_combines_live_buffers);
	T_RUN(test_mem_stats_untagged_is_counted);
	T_RUN(test_mem_stats_total_tracks_simultaneous_peak);
	T_RUN(test_mem_stats_total_resets_to_zero);
	T_RUN(test_mem_stats_disabled);
}
