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
	proc_t *procs; /* sorted by PID */
	size_t n;
	size_t matched; /* processes with matched set */
	double uptime; /* seconds since boot at the scan */
	struct timespec sampled_at;
	buff_t table; /* storage behind procs, when collected */
	buff_t queue; /* indexes for output order and roots */
	buff_t stack; /* indexes for the depth-first tree walk */
	buff_t commands; /* command lines, each NUL-terminated */
} snapshot_t;

/* Free every buffer and zero the snapshot. */
void snapshot_free(snapshot_t *snap);

/* Sort a scanned table by PID for lookups, remembering each scan position. */
void sort_procs(proc_t *procs, size_t n);
/* The index of pid in a table sorted by sort_procs, or UINT32_MAX. */
uint32_t find_proc(const proc_t *procs, size_t n, pid_t pid);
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
