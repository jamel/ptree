/*
 * Reading the processes from the system into a snapshot.
 */

#pragma once

#include <stddef.h>

#include "mem.h"
#include "proc.h"

/*
 * Pick the part of a NUL-separated command line to highlight: the argument
 * whose basename is comm, or else argv[0]'s basename when a process has
 * renamed itself or supplied a different argv[0]. The OS may truncate comm to
 * name_max bytes.
 */
command_name_t find_command_name(const buff_t *cmdline, const char *comm,
				 size_t name_max);
