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

#define main ptree_main
#include "ptree.c"
#undef main

static fake_proc_t fixture[6];

/* The scanned table, in scan order, with no readable command lines. */
static void fill_fixture(void)
{
	static const pid_t pids[] = { 60, 20, 40, 10, 50, 30 };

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

/* Stand in for a scan of procs, as collect would leave it. */
static snapshot_t scanned(proc_t *procs, size_t n)
{
	snapshot_t snap = {
		.procs = procs,
		.n = n,
		.uptime = 1000.0,
		.sampled_at = { .tv_sec = 10 },
	};

	sort_procs(procs, n);
	find_parents(&snap);
	if (link_children(&snap, 0) != 0) {
		exit(2);
	}

	select_procs(&snap);

	return snap;
}

/* Print snap as collect leaves it, then free its buffers. */
static int print(const cli_opts_t *inputs, snapshot_t *snap,
		 const snapshot_t *previous)
{
	int result = print_trees(stdout, inputs, snap, previous);
	snapshot_free(snap);

	return result;
}

static int run(int argc, char **argv)
{
	if (argc != 2) {
		return 2;
	}

	fill_fixture();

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
		{ .pid = 90, .ppid = 900, .matched = 1 },
		{ .pid = 40, .ppid = 20, .matched = 1 },
		{ .pid = 20, .ppid = 10 },
		{ .pid = 10, .matched = 1 },
		{ .pid = 50, .ppid = 40 },
		{ .pid = 70, .ppid = 70, .matched = 1 },
	};
	size_t n = sizeof(procs) / sizeof(*procs);
	for (size_t i = 0; i < n; i++) {
		procs[i].start_ns = 900000000000ULL;
		procs[i].utime_ns = 10000000000ULL;
		procs[i].rss_bytes = 409600;
		strcpy(procs[i].comm, "process");
	}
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

	if (strcmp(argv[1], "duplicates") == 0) {
		proc_t repeated[] = {
			{ .pid = 20, .ppid = 10 },
			{ .pid = 10, .matched = 1 },
			{ .pid = 20, .ppid = 10 },
			{ .pid = 30, .ppid = 20 },
		};
		snapshot_t scan = scanned(repeated, 4);
		return print(&lines, &scan, NULL);
	}

	if (strcmp(argv[1], "siblings") == 0) {
		proc_t family[] = {
			{ .pid = 10 },
			{ .pid = 20, .ppid = 10, .matched = 1 },
			{ .pid = 30, .ppid = 10 },
			{ .pid = 40, .ppid = 10, .matched = 1 },
			{ .pid = 50, .ppid = 20 },
		};
		snapshot_t scan = scanned(family, 5);
		return print(&tree, &scan, NULL);
	}

	if (strncmp(argv[1], "cpu", 3) == 0) {
		for (size_t i = 0; i < 6; i++) {
			procs[i].pid = (pid_t)(i + 1) * 10;
			procs[i].ppid = 0;
			procs[i].matched = 1;
		}
		procs[3].stime_ns = 1000000000ULL;
		snapshot_t current = scanned(procs, 6);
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
						    &empty, NULL);
			if (result != 0) {
				return 1;
			}

			empty.sampled_at.tv_sec = 9;
			empty.sampled_at.tv_nsec = 0;
			result = print(&tree, &current, &empty);
			snapshot_free(&empty);
			return result;
		}

		if (strcmp(argv[1], "cpu-zero-interval") == 0) {
			previous.sampled_at = current.sampled_at;
		}

		if (strcmp(argv[1], "cpu-empty") == 0) {
			previous.n = 0;
		}

		return print(&tree, &current,
			     strcmp(argv[1], "cpu-first") == 0 ? NULL :
								 &previous);
	}

	if (strncmp(argv[1], "usage-hidden", 12) == 0) {
		procs[0].pid = 10;
		procs[0].ppid = 0;
		procs[0].matched = 1;
		procs[1] = (proc_t){ .pid = 20, .ppid = 10, .usage_hidden = 1 };
		strcpy(procs[1].comm, "process");
		snapshot_t current = scanned(procs, 2);
		tree.color = strcmp(argv[1], "usage-hidden-color") == 0;
		return print(&tree, &current, NULL);
	}

	snapshot_t current = scanned(procs, n);
	const cli_opts_t *inputs = strcmp(argv[1], "comma") == 0 ? &comma :
				   strcmp(argv[1], "tree") == 0	 ? &tree :
								   &lines;

	return print(inputs, &current, NULL);
}

int main(int argc, char **argv)
{
	return run(argc, argv);
}
