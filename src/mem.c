#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mem.h"

static int stats_enabled;
static mem_stats_t counters[MEM_TAG_COUNT];
static uint64_t total_current_bytes, total_peak_bytes;

void mem_stats_init(int enabled)
{
	memset(counters, 0, sizeof(counters));
	total_current_bytes = 0;
	total_peak_bytes = 0;
	stats_enabled = enabled;
}

const mem_stats_t *mem_stats_get(mem_tag_t tag)
{
	return &counters[tag];
}

static void print_stats_row(FILE *out, const char *name,
			    const mem_stats_t *stats)
{
	fprintf(out,
		"%-18s %8" PRIu64 " %12" PRIu64 " %8" PRIu64 " %12" PRIu64
		" %8" PRIu64 " %12" PRIu64 " %12" PRIu64 "\n",
		name, stats->alloc_count, stats->alloc_bytes,
		stats->realloc_count, stats->realloc_bytes, stats->free_count,
		stats->free_bytes, stats->peak_bytes);
}

void mem_stats_print(FILE *out)
{
	static const char *const names[] = {
#define MEM_TAG_NAME(tag, name) [tag] = name,
		MEM_TAGS(MEM_TAG_NAME)
#undef MEM_TAG_NAME
	};

	fprintf(out,
		"Buffer memory statistics (bytes):\n"
		"%-18s %8s %12s %8s %12s %8s %12s %12s\n",
		"purpose", "allocs", "alloc_bytes", "reallocs", "grow_bytes",
		"frees", "free_bytes", "peak_bytes");
	mem_stats_t total = { .peak_bytes = total_peak_bytes };
	for (mem_tag_t tag = 0; tag < MEM_TAG_COUNT; tag++) {
		const mem_stats_t *stats = &counters[tag];
		if (!stats->alloc_count) {
			continue;
		}
		print_stats_row(out, names[tag], stats);
		total.alloc_count += stats->alloc_count;
		total.alloc_bytes += stats->alloc_bytes;
		total.realloc_count += stats->realloc_count;
		total.realloc_bytes += stats->realloc_bytes;
		total.free_count += stats->free_count;
		total.free_bytes += stats->free_bytes;
	}
	print_stats_row(out, "total", &total);
}

/* Count bytes more in use by tag's buffers, raising the peaks they reach. */
static void count_growth(mem_stats_t *stats, size_t bytes)
{
	stats->current_bytes += bytes;
	if (stats->current_bytes > stats->peak_bytes) {
		stats->peak_bytes = stats->current_bytes;
	}

	total_current_bytes += bytes;
	if (total_current_bytes > total_peak_bytes) {
		total_peak_bytes = total_current_bytes;
	}
}

buff_t *buff_new(mem_tag_t tag, size_t cap)
{
	if (cap > BUFF_MAX_CAP) {
		return NULL;
	}

	buff_t *buff = malloc(sizeof(*buff) + cap);
	if (!buff) {
		return NULL;
	}

	buff->len = 0;
	buff->cap = (uint32_t)cap;
	buff->tag = tag;

	if (stats_enabled) {
		mem_stats_t *stats = &counters[tag];
		stats->alloc_count++;
		stats->alloc_bytes += cap;
		count_growth(stats, cap);
	}

	return buff;
}

/* Grow by doubling so repeated growth stays cheap. */
int buff_reserve(buff_t **buff, size_t size)
{
	const size_t old_cap = (*buff)->cap;
	if (size <= old_cap) {
		return 0;
	}

	if (size > BUFF_MAX_CAP) {
		return ENOMEM;
	}

	size_t cap = old_cap ? old_cap : BUFF_DEFAULT_CAP;
	while (cap < size) {
		cap = cap > BUFF_MAX_CAP / 2 ? BUFF_MAX_CAP : cap * 2;
	}

	buff_t *grown = realloc(*buff, sizeof(*grown) + cap);
	if (!grown) {
		return ENOMEM;
	}

	if (stats_enabled) {
		mem_stats_t *stats = &counters[grown->tag];
		stats->realloc_count++;
		stats->realloc_bytes += cap - old_cap;
		count_growth(stats, cap - old_cap);
	}

	grown->cap = (uint32_t)cap;
	*buff = grown;

	return 0;
}

void buff_free(buff_t *buff)
{
	if (!buff) {
		return;
	}

	if (stats_enabled) {
		mem_stats_t *stats = &counters[buff->tag];
		stats->free_count++;
		stats->free_bytes += buff->cap;
		stats->current_bytes -= buff->cap;
		total_current_bytes -= buff->cap;
	}

	free(buff);
}

int buff_append(buff_t **buff, const char *data, size_t n)
{
	int rv = buff_reserve(buff, (*buff)->len + n + 1);
	if (rv != 0) {
		return rv;
	}

	buff_t *out = *buff;
	memcpy(out->data + out->len, data, n);
	out->len += n;
	out->data[out->len] = '\0';

	return 0;
}

/* Format into the spare capacity, and again after growing if it didn't fit. */
int buff_printf(buff_t **buff, const char *fmt, ...)
{
	int rv = buff_reserve(buff, (*buff)->len + 1);
	if (rv != 0) {
		return rv;
	}

	buff_t *out = *buff;
	va_list args;
	va_start(args, fmt);
	int n = vsnprintf(out->data + out->len, out->cap - out->len, fmt, args);
	va_end(args);

	if (n < 0) {
		out->data[out->len] = '\0';
		return errno;
	}

	if ((size_t)n >= out->cap - out->len) {
		rv = buff_reserve(buff, out->len + (size_t)n + 1);
		out = *buff;
		if (rv != 0) {
			out->data[out->len] = '\0';
			return rv;
		}

		va_start(args, fmt);
		vsnprintf(out->data + out->len, out->cap - out->len, fmt, args);
		va_end(args);
	}

	out->len += (uint32_t)n;

	return 0;
}
