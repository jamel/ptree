#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "collect.h"

/* memchr() from the end, since macOS lacks GNU memrchr(). */
static const char *rmemchr(const char *s, char c, size_t n)
{
	while (n > 0) {
		n--;
		if (s[n] == c) {
			return s + n;
		}
	}

	return NULL;
}

command_name_t find_command_name(const buff_t *cmdline, const char *comm,
				 size_t name_max)
{
	command_name_t name = { 0 };
	const char *data = cmdline->data;
	const size_t n = cmdline->len;
	const size_t comm_len = strlen(comm);

	for (size_t arg = 0; arg < n;) {
		size_t end = arg + strnlen(data + arg, n - arg);
		const char *slash = rmemchr(data + arg, '/', end - arg);
		size_t base = slash ? (size_t)(slash - data) + 1 : arg;

		int matched =
			comm_len > 0 && end - base >= comm_len &&
			(end - base == comm_len || comm_len == name_max) &&
			memcmp(data + base, comm, comm_len) == 0;
		if (matched) {
			return (command_name_t){ .start = base, .end = end };
		}

		if (arg == 0) {
			name = (command_name_t){ .start = base, .end = end };
		}

		arg = end + 1;
	}

	return name;
}

/*
 * Append pid's command line to buff, keeping its NULs. A read that fails
 * leaves buff as it was, like an empty command line: only ENOMEM is returned.
 */
static int append_cmdline(proc_backend_t *backend, pid_t pid, buff_t *buff)
{
	int rv = proc_read_cmdline(backend, pid, buff);

	return rv == ENOMEM ? rv : 0;
}

static void join_args(char *data, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		if (data[i] == '\0') {
			data[i] = ' ';
		}
	}
}

/* Read the command line into buff and leave buff as it was. Unreadable and
 * empty command lines never match. */
static int matches_filter(proc_backend_t *backend, pid_t pid,
			  const regex_t *filter, int *matched, buff_t *buff)
{
	size_t start = buff->len;
	*matched = 0;

	int rv = append_cmdline(backend, pid, buff);
	if (rv != 0) {
		return rv;
	}

	join_args(buff->data + start, buff->len - start);
	*matched = buff->len > start &&
		   regexec(filter, buff->data + start, 0, NULL, 0) == 0;
	buff->len = start;

	return 0;
}

/* Fill the table in scan order, marking the root or the filter's matches. */
static int scan(proc_backend_t *backend, pid_t root, const regex_t *filter,
		snapshot_t *snap)
{
	pid_t self = getpid();
	size_t n = 0, matched = 0;

	for (;;) {
		int rv = buff_reserve(&snap->table, (n + 1) * sizeof(proc_t));
		if (rv != 0) {
			return rv;
		}

		proc_t *proc = (proc_t *)snap->table.data + n;
		*proc = (proc_t){ 0 };
		rv = proc_scan_next(backend, proc);
		if (rv == ENOENT) {
			break;
		}

		if (rv != 0) {
			return rv;
		}

		if (!filter) {
			proc->matched = proc->pid == root;
		} else if (proc->pid != self) {
			/* ptree's own arguments contain the pattern. */
			int match;
			rv = matches_filter(backend, proc->pid, filter, &match,
					    &snap->commands);
			if (rv != 0) {
				return rv;
			}

			proc->matched = match;
		}

		matched += (size_t)proc->matched;
		n++;
	}

	snap->procs = (proc_t *)snap->table.data;
	snap->n = n;
	snap->matched = matched;

	return 0;
}

int collect(proc_backend_t *backend, pid_t root, const regex_t *filter,
	    snapshot_t *snap)
{
	snap->procs = NULL;
	snap->n = 0;
	snap->matched = 0;
	snap->commands.len = 0;

	int rv = proc_scan_start(backend);
	if (rv != 0) {
		return rv;
	}

	rv = scan(backend, root, filter, snap);
	if (rv != 0) {
		return rv;
	}

	rv = proc_uptime(backend, &snap->uptime);
	if (rv != 0) {
		return rv;
	}

	if (clock_gettime(CLOCK_MONOTONIC, &snap->sampled_at) != 0) {
		return errno;
	}

	rv = index_procs(snap);
	if (rv != 0) {
		return rv;
	}

	find_parents(snap);

	rv = link_children(snap, 0);
	if (rv != 0) {
		return rv;
	}

	select_procs(snap);

	return 0;
}

/* Append the process's command line to commands, NUL-terminated, with its
 * arguments joined by spaces. */
static int read_command(proc_backend_t *backend, size_t name_max, proc_t *proc,
			buff_t *commands)
{
	size_t start = commands->len;

	int rv = append_cmdline(backend, proc->pid, commands);
	if (rv != 0 || commands->len == start) {
		return rv;
	}

	const buff_t cmdline = {
		.data = commands->data + start,
		.len = commands->len - start,
	};
	/* NULs still separate the arguments here, so spaces in paths are safe. */
	proc->name = find_command_name(&cmdline, proc->comm, name_max);
	join_args(cmdline.data, cmdline.len);
	proc->cmdline = (command_name_t){
		.start = start,
		.end = start + cmdline.len,
	};
	commands->len++;

	return 0;
}

int read_commands(proc_backend_t *backend, size_t name_max, snapshot_t *snap)
{
	snap->commands.len = 0;

	for (size_t i = 0; i < snap->n; i++) {
		proc_t *proc = &snap->procs[i];
		proc->cmdline = (command_name_t){ 0 };
		proc->name = (command_name_t){ 0 };
		if (!proc->selected) {
			continue;
		}

		int rv = read_command(backend, name_max, proc, &snap->commands);
		if (rv != 0) {
			return rv;
		}
	}

	return 0;
}
