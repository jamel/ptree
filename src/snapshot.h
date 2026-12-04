/*
 * The process table of one scan and the operations on it that need no
 * backend.
 */

#pragma once

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include <time.h>

#include "mem.h"
#include "proc.h"

typedef struct {
	pid_t pid;
	uint32_t index; /* position in the table */
} pid_key_t;

typedef struct {
	proc_t *procs; /* in scan order */
	size_t n;
	size_t matched; /* processes with matched set */
	double uptime; /* seconds since boot at the scan */
	struct timespec sampled_at;
	buff_t *table; /* storage behind procs, when collected */
	buff_t *keys; /* a pid_key_t per process, sorted by PID */
	buff_t *queue; /* uint32_t indexes for output order */
	buff_t *stack; /* uint32_t indexes for collect's and render's tree walks */
	buff_t *commands; /* command lines, each NUL-terminated */
} snapshot_t;

/* Initialize an empty snapshot with its tagged buffers: 0, or ENOMEM with snap
 * zeroed. */
int snapshot_init(snapshot_t *snap);
/* Free every buffer and zero snap. A zeroed snapshot has none to free. */
void snapshot_free(snapshot_t *snap);

/* Fill keys from the table and sort them by PID: 0 or ENOMEM. */
int index_procs(snapshot_t *snap);
/* The table index of pid, from the keys index_procs sorted, or UINT32_MAX. */
uint32_t find_proc(const snapshot_t *snap, pid_t pid);
/* Look up each process's parent once: UINT32_MAX for a missing or own PID. */
void find_parents(snapshot_t *snap);
/*
 * Rebuild the child lists from parent, in PID order or scan order, leaving
 * that order in queue for select_procs: 0 or ENOMEM.
 */
int link_children(snapshot_t *snap, int scan_order);
/*
 * Select every matched process and its descendants, each once, leaving them
 * in queue in output order: the matched processes in link_children's order,
 * then their descendants breadth first.
 */
void select_procs(snapshot_t *snap);
