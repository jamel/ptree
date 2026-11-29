/*
 * The interface between ptree.c and an OS backend (proc_linux.c or
 * proc_macos.c), with the process types both sides share. Functions that can
 * fail return 0 or a positive errno.
 */

#pragma once

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#include "mem.h"

typedef struct {
	pid_t pid;
	pid_t ppid;
	int selected;
	int usage_hidden; /* CPU and RSS unreadable; 0 = readable */
	uint64_t utime_ns, stime_ns; /* CPU time */
	uint64_t start_ns; /* start time, ns since boot */
	uint64_t rss_bytes;
	char comm[256];
	size_t order; /* position in the scan */
	/* table indices or SIZE_MAX, linked by print_trees */
	size_t parent, child, sibling;
} proc_t;

typedef struct {
	long ncores;
	int pid_min; /* lowest PID a process can have */
	int pid_max; /* highest PID + 1, for the PID column width */
	size_t name_max; /* the name length the OS truncates to */
} proc_system_t;

/* The part of a command line to highlight: [start, end). */
typedef struct {
	size_t start;
	size_t end;
} command_name_t;

typedef struct proc_scan proc_scan_t; /* defined by each backend */

/* Start a scan of every process into *out. */
int proc_scan_open(proc_scan_t **out);

/*
 * Fill *proc with the next process: returns 0 when filled, ENOENT at the end,
 * or another errno. The caller zeroes *proc before each call. The backend
 * fills pid, ppid, comm, the usage fields, and usage_hidden. It skips
 * processes that vanish, and ones whose pid, ppid, and comm it may not read.
 */
int proc_scan_next(proc_scan_t *scan, proc_t *proc, buff_t *buff);

void proc_scan_close(proc_scan_t *scan);

/*
 * Read a raw command line: returns 0, or why it can't be read. A readable one
 * leaves the arguments NUL-separated in data[0..len), with no trailing NUL,
 * and data[len] == '\0'.
 */
int proc_read_cmdline(pid_t pid, buff_t *buff);

/* Seconds since boot, on the same clock as proc_t.start_ns. */
int proc_uptime(double *seconds, buff_t *buff);

/* Read the core count, the PID range, and the name length limit into *sys. */
int proc_read_system(proc_system_t *sys, buff_t *buff);
