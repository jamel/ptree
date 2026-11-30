/*
 * The interface to an OS backend (proc_linux.c or proc_macos.c), with the
 * process types both sides share. ptree.c opens and closes the backend, and
 * collect.c reads the processes through it. Each program links one backend.
 * Functions that can fail return 0 or a positive errno.
 */

#pragma once

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#include "mem.h"

/* A byte range [start, end): a command line in the snapshot's commands, or the
 * part of one to highlight. */
typedef struct {
	uint32_t start;
	uint32_t end;
} span_t;

/* What the tree walks read comes first, so that it shares a cache line. */
typedef struct {
	pid_t pid;
	pid_t ppid;
	/* table indices or UINT32_MAX, set by find_parents and link_children */
	uint32_t parent;
	uint32_t child;
	uint32_t sibling;
	uint8_t matched : 1; /* chosen by -p or -f */
	/* matched, or a descendant of a matched process */
	uint8_t selected : 1;
	uint8_t usage_hidden : 1; /* CPU and RSS unreadable; 0 = readable */
	uint8_t walked : 1; /* queued by collect's walk, which visits each once */
	/* in the snapshot's commands; empty when unread, empty or unreadable */
	span_t cmdline;
	span_t name; /* the part of the command line to highlight */
	uint64_t utime_ns, stime_ns; /* CPU time */
	uint64_t start_ns; /* start time, ns since boot */
	uint64_t rss_bytes;
	char comm[64]; /* up to 63 characters, for Linux kernel threads */
} proc_t;

typedef struct {
	long ncores;
	int pid_min; /* lowest PID a process can have */
	int pid_max; /* highest PID + 1, for the PID column width */
	size_t name_max; /* the name length the OS truncates to */
} proc_system_t;

typedef struct proc_backend proc_backend_t; /* defined by each backend */

/* Open the backend for the run and read the system values into *sys. */
int proc_backend_open(proc_backend_t **out, proc_system_t *sys);

/* Release what proc_backend_open allocated. */
void proc_backend_close(proc_backend_t *backend);

/* Start a scan of every process, rewinding any earlier one. */
int proc_scan_start(proc_backend_t *backend);

/*
 * Fill *proc with the next process: returns 0 when filled, ENOENT at the end,
 * or another errno. The caller zeroes *proc before each call. The backend
 * fills pid, ppid, comm, the usage fields, and usage_hidden. It skips
 * processes that vanish, and ones whose pid, ppid, and comm it may not read.
 */
int proc_scan_next(proc_backend_t *backend, proc_t *proc);

/*
 * Append a raw command line to *out, which may move as it grows: on success
 * (*out)->len grows by its length, the arguments NUL-separated with no
 * trailing NUL, and (*out)->data[(*out)->len] == '\0'. On failure (*out)->len
 * is unchanged.
 */
int proc_read_cmdline(proc_backend_t *backend, pid_t pid, buff_t **out);

/* Seconds since boot, on the same clock as proc_t.start_ns. */
int proc_uptime(proc_backend_t *backend, double *seconds);
