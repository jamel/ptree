#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/* Buffer purposes with their report names, so neither can go without the
 * other. The first is zero, which unlabeled buffers get. */
#define MEM_TAGS(X)                                   \
	X(MEM_UNTAGGED, "untagged")                   \
	X(MEM_FRAME, "frame")                         \
	X(MEM_SNAPSHOT_TABLE, "snapshot.table")       \
	X(MEM_SNAPSHOT_KEYS, "snapshot.keys")         \
	X(MEM_SNAPSHOT_QUEUE, "snapshot.queue")       \
	X(MEM_SNAPSHOT_STACK, "snapshot.stack")       \
	X(MEM_SNAPSHOT_COMMANDS, "snapshot.commands") \
	X(MEM_BACKEND_DIRENTS, "backend.dirents")     \
	X(MEM_BACKEND_FILE, "backend.file")           \
	X(MEM_BACKEND_PROCS, "backend.procs")

#define MEM_TAG_ENUM(tag, name) tag,
typedef enum { MEM_TAGS(MEM_TAG_ENUM) MEM_TAG_COUNT } mem_tag_t;
#undef MEM_TAG_ENUM

typedef struct {
	uint64_t alloc_count, alloc_bytes;
	uint64_t realloc_count, realloc_bytes; /* added capacity only */
	uint64_t free_count, free_bytes;
	uint64_t current_bytes, peak_bytes;
} mem_stats_t;

/* Start a fresh accounting session. Call only when no buffers own storage. */
void mem_stats_init(int enabled);
const mem_stats_t *mem_stats_get(mem_tag_t tag);
/* Print active purposes and totals, with bytes based on capacity, not length. */
void mem_stats_print(FILE *out);

/* Growable storage. The owner frees data and may reuse its capacity. */
typedef struct {
	char *data;
	size_t len, cap;
	mem_tag_t tag;
} buff_t;

/* Make room for at least size bytes: 0, or ENOMEM with buff unchanged. */
int buff_reserve(buff_t *buff, size_t size);
/* Free data and zero its pointer, length and capacity, preserving the tag. */
void buff_free(buff_t *buff);
/* Append n bytes, keeping data NUL-terminated: 0 or ENOMEM. */
int buff_append(buff_t *buff, const char *data, size_t n);
/* Append printf output, keeping data NUL-terminated: 0, ENOMEM, or the errno
 * of a failed vsnprintf. */
int buff_printf(buff_t *buff, const char *fmt, ...)
	__attribute__((format(printf, 2, 3)));
