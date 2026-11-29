/*
 * ptree.c over the fake backend, serving a synthetic process table, so
 * test_snapshot.py can check traversal, rendering, and CPU history exactly.
 * argv[1] names the case to run.
 */

#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "fake_backend.h"

static pid_t fixture_getpid(void);
static int fixture_oom;
static void *fixture_realloc(void *data, size_t size);

#define getpid fixture_getpid
#define realloc fixture_realloc
#define main ptree_main
#include "mem.c"
#include "ptree.c"
#undef main
#undef realloc
#undef getpid

static void *fixture_realloc(void *data, size_t size)
{
	return fixture_oom ? NULL : realloc(data, size);
}

static pid_t fixture_getpid(void)
{
	return 1000000; /* The harness is outside the synthetic process table. */
}

static fake_proc_t fixture[6];

static void set_command(pid_t pid, const char *data, size_t length, int error)
{
	for (size_t i = 0; i < sizeof(fixture) / sizeof(*fixture); i++) {
		if (fixture[i].proc.pid != pid) {
			continue;
		}

		fixture[i].cmdline = data;
		fixture[i].cmdline_len = length;
		fixture[i].cmdline_error = error;
	}
}

/* The scanned table, in scan order. Only the commands modes can read its
 * command lines, and 40's never. */
static void fill_fixture(int commands)
{
	static const pid_t pids[] = { 60, 20, 40, 10, 50, 30 };
	static char long_command[5005];
	static const char control[] = "line\nbreak";

	for (size_t i = 0; i < sizeof(pids) / sizeof(*pids); i++) {
		fixture[i] = (fake_proc_t){
			.proc = {
				.pid = pids[i],
				.start_ns = 900000000000ULL,
				.utime_ns = (uint64_t)pids[i] * 100000000,
				.rss_bytes = 409600,
			},
			.cmdline_error = ENOENT,
		};
		strcpy(fixture[i].proc.comm, "process");
	}

	if (commands) {
		memset(long_command, 'x', 5000);
		memcpy(long_command + 5000, "\0tail", 5);
		set_command(10, long_command, sizeof(long_command), 0);
		set_command(20, "short", 5, 0);
		set_command(30, "", 0, 0);
		set_command(40, NULL, 0, EACCES);
		set_command(50, control, sizeof(control) - 1, 0);
		set_command(60, "before", 6, 0);
	}

	*fake_backend = (proc_backend_t){
		.procs = fixture,
		.n = sizeof(pids) / sizeof(*pids),
		.sys = {
			.ncores = 8,
			.pid_min = 1,
			.pid_max = 4194304,
			.name_max = 15,
		},
		.uptime = 1000.0,
	};
}

static int run(int argc, char **argv, buff_t *buff)
{
	if (argc != 2) {
		return 2;
	}

	int commands = strncmp(argv[1], "commands", 8) == 0;
	fill_fixture(commands);

	static const struct {
		const char *mode;
		fake_call_t call;
		int whole_run; /* through ptree_main rather than print_snapshot */
	} errors[] = {
		{ "error-scan-start", FAKE_SCAN_START, 1 },
		{ "error-scan-next", FAKE_SCAN_NEXT, 0 },
		{ "error-uptime", FAKE_UPTIME, 0 },
		{ "error-open", FAKE_OPEN, 1 },
	};
	for (size_t i = 0; i < sizeof(errors) / sizeof(*errors); i++) {
		if (strcmp(argv[1], errors[i].mode) != 0) {
			continue;
		}

		fake_backend->failing = errors[i].call;
		fake_backend->fail_code = EACCES;
		fake_backend->fail_at = 2;
		if (errors[i].whole_run) {
			char *args[] = { "ptree", "-p", "10", NULL };
			return ptree_main(3, args);
		}

		cli_opts_t inputs = { .format = FORMAT_TREE, .root = 10 };
		return print_snapshot(fake_backend, &inputs, stdout, NULL,
				      buff);
	}

	if (strcmp(argv[1], "locale") == 0) {
		locale_t caller = newlocale(LC_CTYPE_MASK, "C", (locale_t)0);
		locale_t display =
			newlocale(LC_CTYPE_MASK, "C.UTF-8", (locale_t)0);
		if (!caller || !display) {
			return 2;
		}

		locale_t original = uselocale(caller);
		redraw("é界é", 0, display);
		int restored = uselocale((locale_t)0) == caller;
		uselocale(original);
		freelocale(display);
		freelocale(caller);
		if (!restored) {
			fputs("redraw did not restore the caller locale\n",
			      stderr);
		}

		return restored ? 0 : 1;
	}

	proc_t procs[] = {
		{ .pid = 60, .ppid = 20 },
		{ .pid = 90, .ppid = 900, .selected = 1 },
		{ .pid = 40, .ppid = 20, .selected = 1 },
		{ .pid = 20, .ppid = 10 },
		{ .pid = 10, .selected = 1 },
		{ .pid = 50, .ppid = 40 },
		{ .pid = 70, .ppid = 70, .selected = 1 },
	};
	size_t n = sizeof(procs) / sizeof(*procs);
	for (size_t i = 0; i < n; i++) {
		procs[i].start_ns = 900000000000ULL;
		procs[i].utime_ns = 10000000000ULL;
		procs[i].rss_bytes = 409600;
		strcpy(procs[i].comm, "process");
	}
	snapshot_t current = {
		.procs = procs,
		.n = n,
		.sampled_at = { .tv_sec = 10 },
	};
	cli_opts_t tree = { .format = FORMAT_TREE },
		   lines = { .format = FORMAT_LINES };
	cli_opts_t comma = { .format = FORMAT_COMMA };
	proc_backend_t *backend;
	proc_system_t sys;
	int rv = proc_backend_open(&backend, &sys);
	if (rv != 0) {
		return 2;
	}

	read_system(&sys, &tree);

	if (strcmp(argv[1], "oom") == 0) {
		fixture_oom = 1;
		cli_opts_t inputs = tree;
		inputs.root = 10;
		return print_snapshot(backend, &inputs, stdout, NULL, buff);
	}

	if (strcmp(argv[1], "duplicates") == 0) {
		proc_t repeated[] = {
			{ .pid = 20, .ppid = 10 },
			{ .pid = 10, .selected = 1 },
			{ .pid = 20, .ppid = 10 },
			{ .pid = 30, .ppid = 20 },
		};
		snapshot_t scan = { .procs = repeated, .n = 4 };
		sort_procs(repeated, scan.n);
		return print_trees(backend, stdout, &lines, &scan, NULL, buff);
	}

	if (strcmp(argv[1], "siblings") == 0) {
		proc_t family[] = {
			{ .pid = 10 },
			{ .pid = 20, .ppid = 10, .selected = 1 },
			{ .pid = 30, .ppid = 10 },
			{ .pid = 40, .ppid = 10, .selected = 1 },
			{ .pid = 50, .ppid = 20 },
		};
		snapshot_t scan = { .procs = family, .n = 5 };
		sort_procs(family, scan.n);
		return print_trees(backend, stdout, &tree, &scan, NULL, buff);
	}

	/* Hand-built tables stand in for a scan, so sort them as collect_procs does. */
	if (commands) {
		if (strcmp(argv[1], "commands-filter") == 0) {
			cli_opts_t inputs = tree;
			inputs.use_filter = 1;
			if (regcomp(&inputs.filter, "^short$",
				    REG_EXTENDED | REG_NOSUB) != 0) {
				return 2;
			}

			int result = print_snapshot(backend, &inputs, stdout,
						    NULL, buff);
			regfree(&inputs.filter);
			return result;
		}

		current.n = 6;
		for (size_t i = 0; i < current.n; i++) {
			procs[i].pid = (pid_t)(i + 1) * 10;
			procs[i].ppid = 0;
			procs[i].selected = 1;
		}
		sort_procs(procs, current.n);
		tree.color = strcmp(argv[1], "commands-color") == 0;
		rv = print_trees(backend, stdout, &tree, &current, NULL, buff);
		if (rv != 0) {
			return 1;
		}

		set_command(60, "after", 5, 0);

		return print_trees(backend, stdout, &tree, &current, NULL,
				   buff);
	}

	if (strncmp(argv[1], "cpu", 3) == 0) {
		current.n = 6;
		for (size_t i = 0; i < current.n; i++) {
			procs[i].pid = (pid_t)(i + 1) * 10;
			procs[i].ppid = 0;
			procs[i].selected = 1;
		}
		procs[3].stime_ns = 1000000000ULL;
		sort_procs(procs, current.n);
		proc_t old[] = {
			{
				.pid = 10,
				.start_ns = 900000000000ULL,
				.utime_ns = 9000000000ULL,
			},
			{
				.pid = 20,
				.start_ns = 899990000000ULL,
				.utime_ns = 9000000000ULL,
			},
			{
				.pid = 30,
				.start_ns = 900000000000ULL,
				.utime_ns = 10010000000ULL,
			},
			{
				.pid = 40,
				.start_ns = 900000000000ULL,
				.utime_ns = 9000000000ULL,
				.stime_ns = 1010000000ULL,
			},
			{
				.pid = 50,
				.start_ns = 900000000000ULL,
				.utime_ns = 9000000000ULL,
				.usage_hidden = 1,
			},
			{
				.pid = 60,
				.start_ns = 900000000000ULL,
				.utime_ns = 9500000000ULL,
			},
		};
		snapshot_t previous = {
			.procs = old,
			.n = sizeof(old) / sizeof(*old),
			.sampled_at = { .tv_sec = 9 },
		};
		if (strcmp(argv[1], "cpu-after-empty-frame") == 0) {
			snapshot_t empty = { 0 };
			cli_opts_t inputs = tree;
			inputs.root = 999;
			inputs.watch = 1;
			int result = print_snapshot(backend, &inputs, stdout,
						    &empty, buff);
			if (result != 0) {
				return 1;
			}

			empty.sampled_at.tv_sec = 9;
			empty.sampled_at.tv_nsec = 0;
			result = print_trees(backend, stdout, &tree, &current,
					     &empty, buff);
			free(empty.procs);
			return result;
		}

		if (strcmp(argv[1], "cpu-zero-interval") == 0) {
			previous.sampled_at = current.sampled_at;
		}

		if (strcmp(argv[1], "cpu-empty") == 0) {
			previous.n = 0;
		}

		return print_trees(
			backend, stdout, &tree, &current,
			strcmp(argv[1], "cpu-first") == 0 ? NULL : &previous,
			buff);
	}

	if (strncmp(argv[1], "usage-hidden", 12) == 0) {
		current.n = 2;
		procs[0].pid = 10;
		procs[0].ppid = 0;
		procs[0].selected = 1;
		procs[1] = (proc_t){ .pid = 20, .ppid = 10, .usage_hidden = 1 };
		strcpy(procs[1].comm, "process");
		sort_procs(procs, current.n);
		tree.color = strcmp(argv[1], "usage-hidden-color") == 0;
		return print_trees(backend, stdout, &tree, &current, NULL,
				   buff);
	}

	sort_procs(procs, n);
	const cli_opts_t *inputs = strcmp(argv[1], "comma") == 0 ? &comma :
				   strcmp(argv[1], "tree") == 0	 ? &tree :
								   &lines;

	return print_trees(backend, stdout, inputs, &current, NULL, buff);
}

int main(int argc, char **argv)
{
	buff_t buff = { 0 };
	int result = run(argc, argv, &buff);
	buff_free(&buff);

	return result;
}
