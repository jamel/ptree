/*
 * The Linux backend: processes, command lines, uptime, and system values
 * come from /proc.
 */

#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "proc.h"

struct proc_scan {
	DIR *dir;
	uint64_t ns_per_tick;
	uint64_t page_size;
};

/* Replace the contents with the whole file, NUL-terminated. */
static int buff_read_file(const char *path, buff_t *buff)
{
	int fd = open(path, O_RDONLY);
	if (fd < 0) {
		return errno;
	}

	ssize_t count;
	buff->len = 0;

	for (;;) {
		/* one byte and the NUL */
		int rv = buff_reserve(buff, buff->len + 2);
		if (rv != 0) {
			close(fd);
			return rv;
		}

		count = read(fd, buff->data + buff->len,
			     buff->cap - buff->len - 1);
		if (count <= 0) {
			break;
		}
		buff->len += (size_t)count;
	}

	int rv = count < 0 ? errno : 0;
	close(fd);
	buff->data[buff->len] = '\0';

	return rv;
}

/*
 * Read the parent, CPU times, resident memory, and name from /proc/<pid>/stat,
 * converting clock ticks to nanoseconds and pages to bytes.
 *
 * The "stat" file has the form:
 *   <pid> (<comm>) <state> <ppid> ...
 * where <comm> may itself contain spaces and parentheses. To parse safely
 * we locate the LAST ')' and read fields after it.
 */
static int read_stat(pid_t pid, uint64_t ns_per_tick, uint64_t page_size,
		     proc_t *proc, buff_t *buff)
{
	char path[64];
	snprintf(path, sizeof(path), "/proc/%d/stat", (int)pid);
	int rv = buff_read_file(path, buff);
	if (rv != 0) {
		return rv;
	}

	char *lparen = strchr(buff->data, '(');
	char *rparen = strrchr(buff->data, ')');
	if (!lparen || !rparen || rparen <= lparen) {
		return EIO;
	}

	char state;
	int ppid;
	uint64_t utime, stime, starttime;
	long rss;
	if (sscanf(rparen + 1,
		   " %c %d"
		   " %*s %*s %*s %*s %*s %*s %*s %*s %*s" /* fields 5-13 */
		   " %" SCNu64 " %" SCNu64 /* utime, stime */
		   " %*s %*s %*s %*s %*s %*s" /* fields 16-21 */
		   " %" SCNu64 " %*s %ld", /* starttime, vsize, rss */
		   &state, &ppid, &utime, &stime, &starttime, &rss) != 6) {
		return EIO;
	}

	proc->pid = pid;
	proc->ppid = (pid_t)ppid;
	proc->utime_ns = utime * ns_per_tick;
	proc->stime_ns = stime * ns_per_tick;
	proc->start_ns = starttime * ns_per_tick;
	proc->rss_bytes = rss > 0 ? (uint64_t)rss * page_size : 0;
	snprintf(proc->comm, sizeof(proc->comm), "%.*s",
		 (int)(rparen - lparen - 1), lparen + 1);

	return 0;
}

static int is_all_digits(const char *s)
{
	if (!*s) {
		return 0;
	}

	for (; *s; ++s) {
		if (!isdigit((unsigned char)*s)) {
			return 0;
		}
	}

	return 1;
}

int proc_scan_open(proc_scan_t **out)
{
	long ticks = sysconf(_SC_CLK_TCK);
	long page_size = sysconf(_SC_PAGESIZE);
	if (ticks <= 0 || page_size <= 0) {
		return EIO;
	}

	DIR *dir = opendir("/proc");
	if (!dir) {
		return errno;
	}

	proc_scan_t *scan = malloc(sizeof(*scan));
	if (!scan) {
		closedir(dir);
		return ENOMEM;
	}

	*scan = (proc_scan_t){
		.dir = dir,
		.ns_per_tick = 1000000000 / (uint64_t)ticks,
		.page_size = (uint64_t)page_size,
	};
	*out = scan;

	return 0;
}

int proc_scan_next(proc_scan_t *scan, proc_t *proc, buff_t *buff)
{
	/* Skip entries that aren't processes, and processes that have gone. */
	for (;;) {
		/* readdir also returns NULL at the end, leaving errno alone. */
		errno = 0;
		struct dirent *e = readdir(scan->dir);
		if (!e) {
			return errno != 0 ? errno : ENOENT;
		}

		if (!is_all_digits(e->d_name)) {
			continue;
		}

		pid_t pid = (pid_t)atoi(e->d_name);
		int rv = read_stat(pid, scan->ns_per_tick, scan->page_size,
				   proc, buff);
		if (rv == 0) {
			return 0;
		}
	}
}

void proc_scan_close(proc_scan_t *scan)
{
	closedir(scan->dir);
	free(scan);
}

int proc_read_cmdline(pid_t pid, buff_t *buff)
{
	char path[64];
	snprintf(path, sizeof(path), "/proc/%d/cmdline", (int)pid);

	int rv = buff_read_file(path, buff);
	if (rv != 0) {
		return rv;
	}

	if (buff->len > 0 && buff->data[buff->len - 1] == '\0') {
		buff->len--;
	}

	return 0;
}

int proc_uptime(double *seconds, buff_t *buff)
{
	int rv = buff_read_file("/proc/uptime", buff);
	if (rv != 0) {
		return rv;
	}

	if (sscanf(buff->data, "%lf", seconds) != 1) {
		return EIO;
	}

	return 0;
}

/* pid_max is the value where PID allocation wraps. */
static int read_pid_max(int *pid_max, buff_t *buff)
{
	int rv = buff_read_file("/proc/sys/kernel/pid_max", buff);
	if (rv != 0) {
		return rv;
	}

	if (sscanf(buff->data, "%d", pid_max) != 1 || *pid_max <= 1) {
		return EIO;
	}

	return 0;
}

int proc_read_system(proc_system_t *sys, buff_t *buff)
{
	long ncores = sysconf(_SC_NPROCESSORS_ONLN);

	if (ncores <= 0) {
		return EIO;
	}

	int pid_max;
	int rv = read_pid_max(&pid_max, buff);
	if (rv != 0) {
		pid_max = INT32_MAX; /* hidden: use the PID type's limit */
	}

	*sys = (proc_system_t){
		.ncores = ncores,
		.pid_min = 1,
		.pid_max = pid_max,
		.name_max = 15,
	};

	return 0;
}
