/*
 * ptree.c with /proc and sysconf served from a synthetic process table, so
 * test_snapshot.py can check traversal, rendering, and CPU history exactly.
 * argv[1] names the case to run.
 */

#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <dirent.h>
#include <fcntl.h>

static pid_t fixture_getpid(void);
static int fixture_scan;
static int fixture_commands;
static int fixture_oom;
static int fixture_limit_reads;
static void *fixture_realloc(void *data, size_t size);
static DIR *fixture_opendir(const char *path);
static struct dirent *fixture_readdir(DIR *dir);
static int fixture_closedir(DIR *dir);
static int fixture_open(const char *path, int flags);
static long fixture_sysconf(int name);

#define getpid fixture_getpid
#define opendir fixture_opendir
#define readdir fixture_readdir
#define closedir fixture_closedir
#define open fixture_open
#define sysconf fixture_sysconf
#define realloc fixture_realloc
#define main ptree_main
#include "ptree.c"
#undef main
#undef realloc
#undef open
#undef sysconf
#undef opendir
#undef readdir
#undef closedir
#undef getpid

static void *fixture_realloc(void *data, size_t size)
{
	return fixture_oom ? NULL : realloc(data, size);
}

static pid_t fixture_getpid(void)
{
	return 1000000; /* The harness is outside the synthetic process table. */
}

static DIR *fixture_opendir(const char *path)
{
	return fixture_scan ? (DIR *)&fixture_scan : opendir(path);
}

static struct dirent *fixture_readdir(DIR *dir)
{
	static size_t cursor;
	static const char *pids[] = { "60", "20", "40", "10", "50", "30" };
	static struct dirent entry;
	if (!fixture_scan) {
		return readdir(dir);
	}

	if (cursor == 6) {
		return NULL;
	}

	strcpy(entry.d_name, pids[cursor++]);

	return &entry;
}

static int fixture_closedir(DIR *dir)
{
	return fixture_scan ? 0 : closedir(dir);
}

/* Serve fixture contents through a pipe so the production read and close apply. */
static int fixture_file(const char *data, size_t length)
{
	int fds[2];
	if (pipe(fds) != 0) {
		return -1;
	}

	ssize_t written = write(fds[1], data, length);
	close(fds[1]);
	if (written == (ssize_t)length) {
		return fds[0];
	}

	close(fds[0]);

	return -1;
}

static int fixture_open(const char *path, int flags)
{
	static const char uptime[] = "1000.00 0.00\n";
	static const char limit[] = "4194304\n";
	(void)flags;
	if (strcmp(path, "/proc/uptime") == 0) {
		return fixture_file(uptime, sizeof(uptime) - 1);
	}

	if (strcmp(path, "/proc/sys/kernel/pid_max") == 0) {
		fixture_limit_reads++;
		return fixture_file(limit, sizeof(limit) - 1);
	}

	if (fixture_commands && strstr(path, "/cmdline")) {
		static char long_command[5006];
		static const char short_command[] = "short";
		static const char empty[] = "";
		static const char control[] = "line\nbreak";
		static const char before[] = "before";
		static const char after[] = "after";
		static int changed;
		int pid = atoi(path + 6);
		switch (pid) {
		case 10:
			memset(long_command, 'x', 5000);
			memcpy(long_command + 5000, "\0tail", 6);
			return fixture_file(long_command, sizeof(long_command));
		case 20:
			return fixture_file(short_command,
					    sizeof(short_command));
		case 30:
			return fixture_file(empty, sizeof(empty));
		case 50:
			return fixture_file(control, sizeof(control));
		case 60:
			if (changed++) {
				return fixture_file(after, sizeof(after));
			}

			return fixture_file(before, sizeof(before));
		}
	}

	if (fixture_scan && strstr(path, "/stat")) {
		char stat[256];
		int pid = atoi(path + 6);
		int length = snprintf(
			stat, sizeof(stat),
			"%d (process) S 0 0 0 0 0 0 0 0 0 0 %d 0 0 0 0 0 0 0 90000 0 100\n",
			pid, pid * 10);
		return fixture_file(stat, (size_t)length);
	}

	errno = ENOENT;

	return -1;
}

static long fixture_sysconf(int name)
{
	switch (name) {
	case _SC_CLK_TCK:
		return 100;
	case _SC_NPROCESSORS_ONLN:
		return 8;
	case _SC_PAGESIZE:
		return 4096;
	default:
		return sysconf(name);
	}
}

static int run(int argc, char **argv, buff_t *buff)
{
	if (argc != 2) {
		return 2;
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
	if (strcmp(argv[1], "sizes") == 0) {
		static const unsigned long long sizes[] = {
			0,
			1023,
			1024,
			10188,
			10189,
			10240,
			1048063,
			1048064,
			1048576,
			1610612736,
			10737418240ULL,
			1099511627776ULL,
			1125899906842624ULL,
			18446744073709551615ULL,
		};
		for (size_t i = 0; i < sizeof(sizes) / sizeof(*sizes); i++) {
			char text[32];
			format_size(text, sizeof(text), sizes[i]);
			puts(text);
		}
		return 0;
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
	if (read_system(&tree, buff) != 0) {
		return 2;
	}

	if (strcmp(argv[1], "oom") == 0) {
		fixture_scan = 1;
		fixture_oom = 1;
		cli_opts_t inputs = tree;
		inputs.root = 10;
		return print_snapshot(&inputs, stdout, NULL, buff);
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
		return print_trees(stdout, &lines, &scan, NULL, buff);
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
		return print_trees(stdout, &tree, &scan, NULL, buff);
	}

	/* Hand-built tables stand in for a scan, so sort them as collect_procs does. */
	if (strcmp(argv[1], "system-once") == 0) {
		sort_procs(procs, n);
		if (print_trees(stdout, &tree, &current, NULL, buff) != 0) {
			return 1;
		}

		if (print_trees(stdout, &tree, &current, NULL, buff) != 0) {
			return 1;
		}

		printf("pid_max reads: %d\n", fixture_limit_reads);
		return 0;
	}

	if (strncmp(argv[1], "commands", 8) == 0) {
		fixture_commands = 1;
		if (strcmp(argv[1], "commands-filter") == 0) {
			fixture_scan = 1;
			cli_opts_t inputs = tree;
			inputs.use_filter = 1;
			if (regcomp(&inputs.filter, "^short$",
				    REG_EXTENDED | REG_NOSUB) != 0) {
				return 2;
			}

			int result =
				print_snapshot(&inputs, stdout, NULL, buff);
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
		if (print_trees(stdout, &tree, &current, NULL, buff) != 0) {
			return 1;
		}

		return print_trees(stdout, &tree, &current, NULL, buff);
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
			fixture_scan = 1;
			snapshot_t empty = { 0 };
			cli_opts_t inputs = tree;
			inputs.root = 999;
			inputs.watch = 1;
			if (print_snapshot(&inputs, stdout, &empty, buff) !=
			    0) {
				return 1;
			}

			empty.sampled_at.tv_sec = 9;
			empty.sampled_at.tv_nsec = 0;
			int result = print_trees(stdout, &tree, &current,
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
			stdout, &tree, &current,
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
		return print_trees(stdout, &tree, &current, NULL, buff);
	}

	sort_procs(procs, n);
	const cli_opts_t *inputs = strcmp(argv[1], "comma") == 0 ? &comma :
				   strcmp(argv[1], "tree") == 0	 ? &tree :
								   &lines;

	return print_trees(stdout, inputs, &current, NULL, buff);
}

int main(int argc, char **argv)
{
	buff_t buff = { 0 };
	int result = run(argc, argv, &buff);
	free(buff.data);

	return result;
}
