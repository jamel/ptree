/*
 * The parts of the Linux backend that its tests call directly.
 */

#pragma once

#include <stddef.h>
#include <stdint.h>

#include "proc.h"

/* The record layout getdents64 fills a buffer with. */
struct linux_dirent64 {
	uint64_t d_ino;
	int64_t d_off;
	unsigned short d_reclen;
	unsigned char d_type;
	char d_name[];
};

/* proc_backend_open over a procfs at root; "/proc" in production. */
int proc_linux_open_at(const char *root, proc_backend_t **out,
		       proc_system_t *sys);

/* Parse a /proc/<pid>/stat line into proc, all but pid: 0 or EIO. */
int proc_linux_parse_stat(const char *line, uint64_t ns_per_tick,
			  uint64_t page_size, proc_t *proc);

/* Step through a buffer getdents64 filled: 0 with *name set, ENOENT at the end. */
int proc_linux_next_dirent(const char *buf, size_t len, size_t *pos,
			   const char **name);
