/*
 * Reading the processes from the system into a snapshot.
 */

#pragma once

#include <regex.h>
#include <stddef.h>
#include <sys/types.h>

#include "mem.h"
#include "proc.h"
#include "snapshot.h"

/*
 * Pick the part of a command line of len bytes, NUL-separated, to highlight:
 * the argument whose basename is comm, or else argv[0]'s basename when a
 * process has renamed itself or supplied a different argv[0]. The OS may
 * truncate comm to name_max bytes.
 */
span_t find_command_name(const char *cmdline, size_t len, const char *comm,
			 size_t name_max);

/* What collect selects, and whether it keeps their command lines. */
typedef struct {
	pid_t root; /* the process to select, without a filter */
	const regex_t *filter; /* or NULL: matched against full command lines */
	pid_t self; /* ptree's own PID, whose arguments hold the pattern */
	int commands; /* keep the selected processes' command lines */
	size_t name_max; /* the name length the OS truncates comm to */
} collect_query_t;

/*
 * Scan every process into snap, reusing its buffers: index by PID, mark the
 * root or the filter's matches (never self), link children in PID order,
 * select descendants, and record the uptime and the CLOCK_MONOTONIC sampling
 * time. With commands, keep the command lines of the selected processes a
 * tree can show in snap->commands, with NULs turned into spaces and each
 * one's highlight range. No command line is read twice. A process whose command line can't
 * be read gets an empty cmdline; reading one fails the call only with ENOMEM.
 */
int collect(proc_backend_t *backend, const collect_query_t *query,
	    snapshot_t *snap);
