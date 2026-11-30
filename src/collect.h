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

/*
 * Scan every process into snap, reusing its buffers: index by PID, mark the
 * root or the filter's matches (never ptree itself), link children in PID
 * order, select descendants, and record the uptime and the CLOCK_MONOTONIC
 * sampling time.
 */
int collect(proc_backend_t *backend, pid_t root, const regex_t *filter,
	    snapshot_t *snap);

/*
 * Read the selected processes' command lines into snap->commands, with NULs
 * turned into spaces and each one's highlight range. A process whose command
 * line can't be read gets an empty cmdline; only ENOMEM fails the call.
 */
int read_commands(proc_backend_t *backend, size_t name_max, snapshot_t *snap);
