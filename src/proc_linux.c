/*
 * The Linux backend: processes, command lines, uptime, and system values
 * come from /proc.
 */

#define _GNU_SOURCE

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "proc_linux.h"

#define DIRENTS_SIZE (32 << 10)
#define TASK_COMM_LEN 16

struct proc_backend {
	int root_fd;
	buff_t *dirents; /* len is how much getdents64 filled */
	size_t dirent_pos;
	buff_t *file;
	uint64_t ns_per_tick;
	uint64_t page_size;
};

/* Append the whole file at path under root_fd to *buff, NUL-terminated. On
 * failure (*buff)->len is unchanged. */
static int read_file_at(int root_fd, const char *path, buff_t **buff)
{
	int fd = openat(root_fd, path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) {
		return errno;
	}

	size_t start = (*buff)->len;
	ssize_t count;

	for (;;) {
		/* one byte and the NUL */
		int rv = buff_reserve(buff, (*buff)->len + 2);
		if (rv != 0) {
			close(fd);
			(*buff)->len = start;
			return rv;
		}

		buff_t *out = *buff;
		count = read(fd, out->data + out->len, out->cap - out->len - 1);
		if (count <= 0) {
			break;
		}

		out->len += (uint32_t)count;
	}

	int rv = count < 0 ? errno : 0;
	close(fd);
	if (rv != 0) {
		(*buff)->len = start;
		return rv;
	}

	(*buff)->data[(*buff)->len] = '\0';

	return 0;
}

/*
 * The "stat" file has the form:
 *   <pid> (<comm>) <state> <ppid> ...
 * where <comm> may itself contain spaces and parentheses. To parse safely
 * we locate the LAST ')' and read fields after it. Clock ticks become
 * nanoseconds and pages bytes.
 */
int proc_linux_parse_stat(const char *line, uint64_t ns_per_tick,
			  uint64_t page_size, proc_t *proc)
{
	const char *lparen = strchr(line, '(');
	const char *rparen = strrchr(line, ')');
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

	proc->ppid = (pid_t)ppid;
	proc->utime_ns = utime * ns_per_tick;
	proc->stime_ns = stime * ns_per_tick;
	proc->start_ns = starttime * ns_per_tick;
	proc->rss_bytes = rss > 0 ? (uint64_t)rss * page_size : 0;
	snprintf(proc->comm, sizeof(proc->comm), "%.*s",
		 (int)(rparen - lparen - 1), lparen + 1);

	return 0;
}

int proc_linux_next_dirent(const char *buf, size_t len, size_t *pos,
			   const char **name)
{
	if (*pos >= len) {
		return ENOENT;
	}

	const struct linux_dirent64 *record =
		(const struct linux_dirent64 *)(buf + *pos);
	*name = record->d_name;
	*pos += record->d_reclen;

	return 0;
}

static int read_stat(proc_backend_t *backend, pid_t pid, proc_t *proc)
{
	char path[32];
	snprintf(path, sizeof(path), "%d/stat", (int)pid);
	backend->file->len = 0;

	int rv = read_file_at(backend->root_fd, path, &backend->file);
	if (rv != 0) {
		return rv;
	}

	rv = proc_linux_parse_stat(backend->file->data, backend->ns_per_tick,
				   backend->page_size, proc);
	if (rv != 0) {
		return rv;
	}

	proc->pid = pid;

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

/* pid_max is the value where PID allocation wraps. */
static int read_pid_max(proc_backend_t *backend, int *pid_max)
{
	backend->file->len = 0;

	int rv = read_file_at(backend->root_fd, "sys/kernel/pid_max",
			      &backend->file);
	if (rv != 0) {
		return rv;
	}

	if (sscanf(backend->file->data, "%d", pid_max) != 1 || *pid_max <= 1) {
		return EIO;
	}

	return 0;
}

int proc_linux_open_at(const char *root, proc_backend_t **out,
		       proc_system_t *sys)
{
	long ticks = sysconf(_SC_CLK_TCK);
	long page_size = sysconf(_SC_PAGESIZE);
	long ncores = sysconf(_SC_NPROCESSORS_ONLN);
	if (ticks <= 0 || page_size <= 0 || ncores <= 0) {
		return EIO;
	}

	proc_backend_t *backend = calloc(1, sizeof(*backend));
	if (!backend) {
		return ENOMEM;
	}

	backend->dirents = buff_new(MEM_BACKEND_DIRENTS, DIRENTS_SIZE);
	backend->file = buff_new(MEM_BACKEND_FILE, BUFF_DEFAULT_CAP);
	int rv = backend->dirents && backend->file ? 0 : ENOMEM;
	if (rv == 0) {
		backend->root_fd =
			open(root, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
		if (backend->root_fd < 0) {
			rv = errno;
		}
	}

	if (rv != 0) {
		buff_free(backend->dirents);
		buff_free(backend->file);
		free(backend);
		return rv;
	}

	backend->ns_per_tick = 1000000000 / (uint64_t)ticks;
	backend->page_size = (uint64_t)page_size;

	int pid_max;
	rv = read_pid_max(backend, &pid_max);
	if (rv != 0) {
		pid_max = INT32_MAX; /* hidden: use the PID type's limit */
	}

	*sys = (proc_system_t){
		.ncores = ncores,
		.pid_min = 1,
		.pid_max = pid_max,
		.name_max = TASK_COMM_LEN - 1,
	};
	*out = backend;

	return 0;
}

int proc_backend_open(proc_backend_t **out, proc_system_t *sys)
{
	return proc_linux_open_at("/proc", out, sys);
}

void proc_backend_close(proc_backend_t *backend)
{
	close(backend->root_fd);
	buff_free(backend->dirents);
	buff_free(backend->file);
	free(backend);
}

int proc_scan_start(proc_backend_t *backend)
{
	if (lseek(backend->root_fd, 0, SEEK_SET) < 0) {
		return errno;
	}

	backend->dirents->len = 0;
	backend->dirent_pos = 0;

	return 0;
}

/* Read the next batch of directory records: ENOENT once none are left. */
static int fill_dirents(proc_backend_t *backend)
{
	long count = syscall(SYS_getdents64, backend->root_fd,
			     backend->dirents->data, backend->dirents->cap);
	if (count < 0) {
		return errno;
	}

	if (count == 0) {
		return ENOENT;
	}

	backend->dirents->len = (uint32_t)count;
	backend->dirent_pos = 0;

	return 0;
}

int proc_scan_next(proc_backend_t *backend, proc_t *proc)
{
	/* Skip entries that aren't processes, and processes that have gone. */
	for (;;) {
		const char *name;
		int rv = proc_linux_next_dirent(backend->dirents->data,
						backend->dirents->len,
						&backend->dirent_pos, &name);
		if (rv == ENOENT) {
			rv = fill_dirents(backend);
			if (rv != 0) {
				return rv;
			}

			continue;
		}

		if (!is_all_digits(name)) {
			continue;
		}

		rv = read_stat(backend, (pid_t)atoi(name), proc);
		if (rv == 0 || rv == ENOMEM) {
			return rv;
		}
	}
}

int proc_read_cmdline(proc_backend_t *backend, pid_t pid, buff_t **out)
{
	char path[32];
	snprintf(path, sizeof(path), "%d/cmdline", (int)pid);
	size_t start = (*out)->len;

	int rv = read_file_at(backend->root_fd, path, out);
	if (rv != 0) {
		return rv;
	}

	buff_t *buff = *out;
	if (buff->len > start && buff->data[buff->len - 1] == '\0') {
		buff->len--;
	}

	return 0;
}

int proc_uptime(proc_backend_t *backend, double *seconds)
{
	backend->file->len = 0;

	int rv = read_file_at(backend->root_fd, "uptime", &backend->file);
	if (rv != 0) {
		return rv;
	}

	if (sscanf(backend->file->data, "%lf", seconds) != 1) {
		return EIO;
	}

	return 0;
}
