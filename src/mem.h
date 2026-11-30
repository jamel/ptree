#pragma once

#include <stdalign.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/* A starting capacity for buffers whose size isn't known in advance, and the
 * first step of growing an empty one. */
#define BUFF_DEFAULT_CAP 4096
/* The largest capacity, which keeps the whole allocation within 4 GiB. */
#define BUFF_MAX_CAP ((size_t)UINT32_MAX - sizeof(buff_t))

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

/* Start a fresh accounting session. Call only when no buffers exist. */
void mem_stats_init(int enabled);
const mem_stats_t *mem_stats_get(mem_tag_t tag);
/* Print active purposes and totals, with bytes based on capacity, not length. */
void mem_stats_print(FILE *out);

/*
 * Growable storage, allocated in one piece with its header. Growing may move
 * it, so the functions that grow take the owner's pointer and update it.
 */
typedef struct {
	uint32_t len, cap;
	mem_tag_t tag;
	alignas(max_align_t) char data[]; /* cap bytes, aligned for any type */
} buff_t;

/* An empty buffer for tag with room for cap bytes, or NULL when out of memory
 * or cap is over BUFF_MAX_CAP. */
buff_t *buff_new(mem_tag_t tag, size_t cap);
/* Make room for at least size bytes: 0, or ENOMEM with *buff unchanged. */
int buff_reserve(buff_t **buff, size_t size);
/* Free buff, which may be NULL. */
void buff_free(buff_t *buff);
/* Append n bytes, keeping data NUL-terminated: 0 or ENOMEM. */
int buff_append(buff_t **buff, const char *data, size_t n);
/* Append printf output, keeping data NUL-terminated: 0, ENOMEM, or the errno
 * of a failed vsnprintf. */
int buff_printf(buff_t **buff, const char *fmt, ...)
	__attribute__((format(printf, 2, 3)));
