/*
 * The process table of one scan and the operations on it that need no
 * backend.
 */

#pragma once

#include <stddef.h>
#include <sys/types.h>
#include <time.h>

#include "proc.h"

typedef struct {
	proc_t *procs;
	size_t n;
	size_t matched; /* processes the scan selected */
	struct timespec sampled_at;
} snapshot_t;

/* Sort a scanned table by PID for lookups, remembering each scan position. */
void sort_procs(proc_t *procs, size_t n);
/* The index of pid in a table sorted by sort_procs, or SIZE_MAX. */
size_t find_proc(const proc_t *procs, size_t n, pid_t pid);
