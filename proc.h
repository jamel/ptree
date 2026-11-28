/*
 * The interface between ptree.c and an OS backend (proc_linux.c or
 * proc_macos.c), with the process types both sides share.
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

typedef struct proc_scan proc_scan_t; /* defined by each backend */

/* Start a scan of every process. Returns NULL with errno set on failure. */
proc_scan_t *proc_scan_open(void);

/*
 * Fill *proc with the next process: returns 1 when filled, 0 at the end. The
 * caller zeroes *proc before each call. The backend fills pid, ppid, comm,
 * the usage fields, and usage_hidden, and skips processes that vanish.
 */
int proc_scan_next(proc_scan_t *scan, proc_t *proc, buff_t *buff);

void proc_scan_close(proc_scan_t *scan);

/*
 * Read a raw command line: returns 1 if readable, 0 if not. A readable one
 * leaves the arguments NUL-separated in data[0..len), with no trailing NUL,
 * and data[len] == '\0'.
 */
int proc_read_cmdline(pid_t pid, buff_t *buff);

/* Seconds since boot, on the same clock as proc_t.start_ns. Returns 0, or -1
 * with errno set. */
int proc_uptime(double *seconds, buff_t *buff);

/* Returns 0, or -1 with errno set. */
int proc_read_system(proc_system_t *sys, buff_t *buff);
