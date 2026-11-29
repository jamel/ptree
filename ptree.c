/*
 * ptree - print root PIDs and all of their descendants.
 *
 * Usage: ptree [OPTIONS] (-p <pid> | -f <pattern>)
 * Filters are extended regular expressions matched against full command lines.
 *
 * Scans the processes once through the OS backend (proc.h) to build a flat
 * (pid, ppid) table, then BFS-traverses from the given or matching roots.
 */

#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700

#include <ctype.h>
#include <errno.h>
#include <getopt.h>
#include <inttypes.h>
#include <limits.h>
#include <locale.h>
#include <math.h>
#include <regex.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#include <wchar.h>

#include "mem.h"
#include "proc.h"

#ifndef PTREE_GIT_COMMIT
#define PTREE_GIT_COMMIT "unknown"
#endif

#ifndef PTREE_BUILD_DATE
#define PTREE_BUILD_DATE "unknown"
#endif

/* --- Types -------------------------------------------------------------- */

typedef struct {
	proc_t *procs;
	size_t n;
	size_t matched; /* processes the scan selected */
	struct timespec sampled_at;
} snapshot_t;

typedef struct {
	size_t start, end;
} command_name_t;

typedef enum {
	FORMAT_TREE,
	FORMAT_LINES,
	FORMAT_COMMA,
} format_t;

typedef struct {
	pid_t root;
	const char *root_arg; /* -p as given, for errors */
	format_t format;
	int color;
	int use_filter;
	regex_t filter;
	int watch;
	struct timespec interval;
	/* System values, read once per run by read_system. pid_min checks -p;
	 * the rest is for tree output. */
	int pid_min;
	int pid_width, cpu_width, mem_width;
	size_t name_max;
} cli_opts_t;

typedef enum {
	PARSE_OK,
	PARSE_EXIT,
	PARSE_ERROR,
} parse_result_t;

/* --- Scanning processes ------------------------------------------------- */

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

/*
 * Pick the part of a NUL-separated command line to highlight: the argument
 * whose basename is comm, or else argv[0]'s basename when a process has
 * renamed itself or supplied a different argv[0]. The OS may truncate comm to
 * name_max bytes.
 */
static command_name_t find_command_name(const buff_t *cmdline, const char *comm,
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

/* Read a command line into buff with its arguments joined by spaces, leaving
 * its length in buff->len. */
static int read_cmdline(pid_t pid, buff_t *buff, const char *comm,
			size_t name_max, command_name_t *name)
{
	int rv = proc_read_cmdline(pid, buff);
	if (rv != 0) {
		return rv;
	}

	if (name) {
		/* NULs still separate the arguments here, so spaces in paths are safe. */
		*name = find_command_name(buff, comm, name_max);
	}

	for (size_t i = 0; i < buff->len; i++) {
		if (buff->data[i] == '\0') {
			buff->data[i] = ' ';
		}
	}

	return 0;
}

/* Unreadable and empty command lines never match. */
static int matches_filter(pid_t pid, const regex_t *filter, buff_t *buff)
{
	int rv = read_cmdline(pid, buff, NULL, 0, NULL);
	if (rv != 0 || !*buff->data) {
		return 0;
	}

	return regexec(filter, buff->data, 0, NULL, 0) == 0;
}

static int compare_pid(const void *a, const void *b)
{
	pid_t left = ((const proc_t *)a)->pid;
	pid_t right = ((const proc_t *)b)->pid;

	return (left > right) - (left < right);
}

/* Sort a scanned table by PID for lookups, remembering each scan position. */
static void sort_procs(proc_t *procs, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		procs[i].order = i;
	}

	if (n > 1) {
		qsort(procs, n, sizeof(*procs), compare_pid);
	}
}

/* Scan the processes into a table sorted by PID, selecting the root or filter
 * matches. */
static int collect_procs(snapshot_t *out, pid_t root, const regex_t *filter,
			 buff_t *buff)
{
	proc_scan_t *scan;
	int rv = proc_scan_open(&scan);
	if (rv != 0) {
		return rv;
	}

	buff_t table = { 0 };
	size_t n = 0, matched = 0;
	pid_t self = getpid();

	for (;;) {
		rv = buff_reserve(&table, (n + 1) * sizeof(proc_t));
		if (rv != 0) {
			break;
		}

		proc_t *proc = (proc_t *)table.data + n;
		*proc = (proc_t){ 0 };
		rv = proc_scan_next(scan, proc, buff);
		if (rv != 0) {
			break;
		}

		if (filter) {
			/* ptree's own arguments contain the pattern. */
			proc->selected =
				proc->pid != self &&
				matches_filter(proc->pid, filter, buff);
		} else {
			proc->selected = proc->pid == root;
		}
		matched += (size_t)proc->selected;
		n++;
	}
	proc_scan_close(scan);

	if (rv != ENOENT) {
		buff_free(&table);
		return rv;
	}

	sort_procs((proc_t *)table.data, n);
	out->procs = (proc_t *)table.data;
	out->n = n;
	out->matched = matched;

	return 0;
}

/* --- Selection and output ----------------------------------------------- */

/* Look up a PID in a sorted process table. */
static size_t find_proc(const proc_t *procs, size_t n, pid_t pid)
{
	size_t low = 0, high = n;

	while (low < high) {
		size_t mid = low + (high - low) / 2;
		if (procs[mid].pid < pid) {
			low = mid + 1;
		} else if (procs[mid].pid > pid) {
			high = mid;
		} else {
			return mid;
		}
	}

	return SIZE_MAX;
}

/* Keep text on one display line, including in terminal watch mode: control
 * characters become '?'. */
static void print_text(FILE *out, const char *text, size_t n)
{
	size_t start = 0;

	for (size_t i = 0; i < n; i++) {
		if (iscntrl((unsigned char)text[i])) {
			fwrite(text + start, 1, i - start, out);
			fputc('?', out);
			start = i + 1;
		}
	}

	fwrite(text + start, 1, n - start, out);
}

/* Print a command, dimming what precedes its name and brightening the name. */
static void print_command(FILE *out, const char *command, size_t n,
			  command_name_t name, int color)
{
	if (!color) {
		print_text(out, command, n);
		return;
	}

	if (name.start) {
		fputs("\033[90m", out);
		print_text(out, command, name.start);
	}

	fputs("\033[97m", out);
	print_text(out, command + name.start, name.end - name.start);
	fputs("\033[0m", out);
	print_text(out, command + name.end, n - name.end);
}

static const char *usage_color(double value, double yellow, double red)
{
	if (value >= red) {
		return "\033[31m";
	}
	if (value >= yellow) {
		return "\033[33m";
	}
	return "\033[32m";
}

/*
 * Format a byte count in 1024-based units as ls -h does: no suffix below 1K,
 * one decimal below 10, and whole numbers above. A value that would round to
 * 1024 takes the next unit, so sizes below 1024T fit in five columns.
 */
static void format_size(char *text, size_t size, uint64_t bytes)
{
	static const char units[] = "KMGT";

	if (bytes < 1024) {
		snprintf(text, size, "%" PRIu64, bytes);
		return;
	}

	double value = (double)bytes / 1024;
	size_t unit = 0;
	while (value >= 1023.5 && unit + 1 < sizeof(units) - 1) {
		value /= 1024;
		unit++;
	}

	snprintf(text, size, "%.*f%c", value < 9.95 ? 1 : 0, value,
		 units[unit]);
}

/* Only called for processes whose usage is readable. */
static double cpu_usage(const proc_t *proc, const snapshot_t *previous,
			double uptime, double interval)
{
	/* Watch frames use the CPU time consumed since the last scan. */
	if (interval > 0) {
		size_t index =
			find_proc(previous->procs, previous->n, proc->pid);
		if (index != SIZE_MAX) {
			const proc_t *old = &previous->procs[index];
			/* A reused PID belongs to a different process, and a
			 * hidden sample has no counters to subtract. */
			if (!old->usage_hidden &&
			    old->start_ns == proc->start_ns &&
			    proc->utime_ns >= old->utime_ns &&
			    proc->stime_ns >= old->stime_ns) {
				double used_ns = (double)(proc->utime_ns -
							  old->utime_ns) +
						 (double)(proc->stime_ns -
							  old->stime_ns);
				return 100.0 * used_ns / 1e9 / interval;
			}
		}
	}

	/* One-shot output and a process's first sample use the lifetime average. */
	double elapsed = uptime - (double)proc->start_ns / 1e9;
	return elapsed > 0 ? 100.0 *
				     ((double)proc->utime_ns +
				      (double)proc->stime_ns) /
				     1e9 / elapsed :
			     0;
}

/* Render the tree under each root. print_trees has linked every child list. */
static int print_forest(FILE *out, const cli_opts_t *inputs,
			const snapshot_t *current, const snapshot_t *previous,
			const size_t *roots, size_t nroots, buff_t *buff)
{
	const proc_t *procs = current->procs;
	int color = inputs->color;
	double uptime;

	int rv = proc_uptime(&uptime, buff);
	if (rv != 0) {
		return rv;
	}

	double interval = 0;
	if (previous && previous->procs) {
		interval = (double)(current->sampled_at.tv_sec -
				    previous->sampled_at.tv_sec) +
			   (current->sampled_at.tv_nsec -
			    previous->sampled_at.tv_nsec) /
				   1e9;
	}

	size_t *ancestors = malloc(current->n * sizeof(*ancestors));
	if (!ancestors) {
		return ENOMEM;
	}

	const char *reset = color ? "\033[0m" : "";
	fprintf(out, "%s%*s %*s %*s %s%s\n", color ? "\033[1m" : "",
		inputs->pid_width, "PID", inputs->cpu_width, "%CPU",
		inputs->mem_width, "RSS", "COMMAND", reset);

	size_t depth = 0, root = 0;
	for (size_t cur = nroots ? roots[0] : SIZE_MAX; cur != SIZE_MAX;) {
		const proc_t *proc = &procs[cur];
		command_name_t name = { 0 };
		rv = read_cmdline(proc->pid, buff, proc->comm, inputs->name_max,
				  color ? &name : NULL);
		int readable = (rv == 0);
		fprintf(out, "%s%*d%s ", color ? "\033[36m" : "",
			inputs->pid_width, (int)proc->pid, reset);
		if (proc->usage_hidden) {
			fprintf(out, "%*s %*s ", inputs->cpu_width, "-",
				inputs->mem_width, "-");
		} else {
			double cpu =
				cpu_usage(proc, previous, uptime, interval);
			uint64_t bytes = proc->rss_bytes;
			char rss[16];
			format_size(rss, sizeof(rss), bytes);
			fprintf(out, "%s%*.1f%s %s%*s%s ",
				color ? usage_color(cpu, 50, 90) : "",
				inputs->cpu_width, cpu, reset,
				color ? usage_color((double)bytes, 100 << 20,
						    1 << 30) :
					"",
				inputs->mem_width, rss, reset);
		}
		if (color && depth) {
			fputs("\033[2m", out);
		}
		for (size_t i = 1; i < depth; i++) {
			fputs(procs[ancestors[i]].sibling != SIZE_MAX ? " |  " :
									"    ",
			      out);
		}
		if (depth) {
			fputs(" \\_ ", out);
			fputs(reset, out);
		}
		if (readable && buff->len) {
			print_command(out, buff->data, buff->len, name, color);
		} else {
			size_t length = strlen(proc->comm);
			fputc('[', out);
			print_command(out, proc->comm, length,
				      (command_name_t){ .end = length }, color);
			fputc(']', out);
		}
		fputc('\n', out);

		if (proc->child != SIZE_MAX) {
			ancestors[depth++] = cur;
			cur = proc->child;
			continue;
		}
		while (depth > 0 && procs[cur].sibling == SIZE_MAX) {
			cur = ancestors[--depth];
		}
		if (depth > 0) {
			cur = procs[cur].sibling;
		} else {
			/* A root's sibling link belongs to its unselected parent. */
			cur = ++root < nroots ? roots[root] : SIZE_MAX;
		}
	}

	free(ancestors);

	return 0;
}

/*
 * Link children, then BFS from the selected processes, selecting each
 * descendant once. Lists keep scan order; tree siblings are in PID order.
 * The table must be sorted by sort_procs, as collect_procs returns it.
 */
static int print_trees(FILE *out, const cli_opts_t *inputs, snapshot_t *current,
		       const snapshot_t *previous, buff_t *buff)
{
	proc_t *procs = current->procs;
	size_t n = current->n;
	int tree = inputs->format == FORMAT_TREE;
	size_t *queue = malloc(n * sizeof(*queue));
	if (!queue) {
		return ENOMEM;
	}

	/* Queue every process in output order, then link back to front so that
     * each child list follows the same order. */
	for (size_t i = 0; i < n; i++) {
		queue[tree ? i : procs[i].order] = i;
		procs[i].child = SIZE_MAX;
	}

	for (size_t i = n; i-- > 0;) {
		size_t child = queue[i];
		size_t parent = find_proc(procs, n, procs[child].ppid);
		if (parent == child) {
			parent = SIZE_MAX;
		}
		procs[child].parent = parent;
		procs[child].sibling = SIZE_MAX;
		if (parent != SIZE_MAX) {
			procs[child].sibling = procs[parent].child;
			procs[parent].child = child;
		}
	}

	/* Keep the matched processes at the front and append their descendants. */
	size_t head = 0, tail = 0;
	for (size_t i = 0; i < n; i++) {
		if (procs[queue[i]].selected) {
			queue[tail++] = queue[i];
		}
	}

	size_t matched = tail;
	while (head < tail) {
		size_t cur = queue[head++];
		for (size_t child = procs[cur].child; child != SIZE_MAX;
		     child = procs[child].sibling) {
			if (!procs[child].selected) {
				procs[child].selected = 1;
				queue[tail++] = child;
			}
		}
	}

	int result = 0;
	if (tree) {
		/* Of the processes matched up front, those whose parent is absent or
         * unselected are the roots of the displayed forest. */
		size_t nroots = 0;
		for (size_t i = 0; i < matched; i++) {
			size_t parent = procs[queue[i]].parent;
			if (parent == SIZE_MAX || !procs[parent].selected) {
				queue[nroots++] = queue[i];
			}
		}
		result = print_forest(out, inputs, current, previous, queue,
				      nroots, buff);
	} else {
		char separator = inputs->format == FORMAT_COMMA ? ',' : '\n';
		for (size_t i = 0; i < tail; i++) {
			fprintf(out, "%d", (int)procs[queue[i]].pid);
			fputc(i + 1 < tail ? separator : '\n', out);
		}
	}

	free(queue);

	return result;
}

/* --- Command-line options ----------------------------------------------- */

/* On PARSE_OK, the caller must free filter if use_filter is set. */
static parse_result_t parse_opts(int argc, char **argv, cli_opts_t *inputs)
{
	*inputs = (cli_opts_t){ .interval = { .tv_sec = 5 } };

	const char *pid_arg = NULL;
	const char *pattern_arg = NULL;
	const char *interval_arg = NULL;

	static const struct option options[] = {
		{ "comma", no_argument, NULL, 'c' },
		{ "list", no_argument, NULL, 'l' },
		{ "pid", required_argument, NULL, 'p' },
		{ "filter", required_argument, NULL, 'f' },
		{ "watch", optional_argument, NULL, 'w' },
		{ "version", no_argument, NULL, 'v' },
		{ "help", no_argument, NULL, 'h' },
		{ NULL, 0, NULL, 0 }
	};

	int opt;
	while ((opt = getopt_long(argc, argv, "clp:f:h", options, NULL)) !=
	       -1) {
		switch (opt) {
		case 'c':
			inputs->format = FORMAT_COMMA;
			break;
		case 'l':
			/* -c wins in either order */
			if (inputs->format == FORMAT_TREE) {
				inputs->format = FORMAT_LINES;
			}
			break;
		case 'p':
			pid_arg = optarg;
			break;
		case 'f':
			pattern_arg = optarg;
			break;
		case 'w':
			inputs->watch = 1;
			interval_arg = optarg;
			if (!interval_arg && optind < argc &&
			    argv[optind][0] != '-') {
				interval_arg = argv[optind++];
			}
			break;
		case 'v':
			printf("ptree 1.0.0 (%s, %s)\n"
			       "Copyright (C) 2026 Sergey Polovko <sergey@polovko.me>\n"
			       "License MIT <https://opensource.org/license/mit>\n",
			       PTREE_GIT_COMMIT, PTREE_BUILD_DATE);
			return PARSE_EXIT;
		case 'h':
			printf("usage: %s [OPTIONS] (-p <pid> | -f <pattern>)\n"
			       "\n"
			       "Show process trees with PID, %%CPU, RSS, and command by default.\n"
			       "RSS is resident memory in 1024-based units: K, M, G, T.\n"
			       "Color on terminals unless NO_COLOR is nonempty or TERM=dumb.\n"
			       "CPU colors: green <50%%, yellow <90%%, red >=90%%.\n"
			       "Memory colors: green <100M, yellow <1G, red >=1G.\n"
			       "\n"
			       "Options:\n"
			       "  -l, --list              Show a newline-separated PID list instead of a tree.\n"
			       "  -c, --comma             Show a comma-separated PID list instead of a tree.\n"
			       "  -p, --pid <pid>         Select a root process by PID.\n"
			       "  -f, --filter <pattern>  Match full command lines using an extended regex.\n"
			       "      --watch [interval]  Refresh every interval seconds (default: 5; Ctrl-C to stop).\n"
			       "                         Tree CPU usage is measured between refreshes after the first sample.\n"
			       "      --version           Display version information and exit.\n"
			       "  -h, --help              Display this help and exit.\n",
			       argv[0]);
			return PARSE_EXIT;
		default:
			return PARSE_ERROR;
		}
	}

	if (optind != argc || (!pid_arg && !pattern_arg) ||
	    (pid_arg && pattern_arg)) {
		fprintf(stderr,
			"usage: %s [OPTIONS] (-p <pid> | -f <pattern>)\n",
			argv[0]);
		return PARSE_ERROR;
	}

	if (interval_arg) {
		char *end;
		errno = 0;
		double seconds = strtod(interval_arg, &end);
		if (errno != 0 || end == interval_arg || *end != '\0' ||
		    !isfinite(seconds) || seconds < 1e-9 ||
		    seconds > INT32_MAX) {
			fprintf(stderr, "invalid watch interval: %s\n",
				interval_arg);
			return PARSE_ERROR;
		}
		inputs->interval.tv_sec = (time_t)seconds;
		inputs->interval.tv_nsec =
			(long)((seconds - (double)inputs->interval.tv_sec) *
			       1e9);
	}

	if (pattern_arg) {
		int error = regcomp(&inputs->filter, pattern_arg,
				    REG_EXTENDED | REG_NOSUB);
		if (error != 0) {
			char message[256];
			regerror(error, &inputs->filter, message,
				 sizeof(message));
			fprintf(stderr, "invalid filter: %s\n", message);
			return PARSE_ERROR;
		}
		inputs->use_filter = 1;
	} else {
		char *end;
		long v = strtol(pid_arg, &end, 10);
		/* main checks the low end once read_system knows it. */
		if (end == pid_arg || *end != '\0' || v < 0 || v > INT32_MAX) {
			fprintf(stderr, "invalid pid: %s\n", pid_arg);
			return PARSE_ERROR;
		}
		inputs->root = (pid_t)v;
		inputs->root_arg = pid_arg;
	}

	return PARSE_OK;
}

/* --- Frames and main loop ----------------------------------------------- */

static void report(const char *what, int rv)
{
	fprintf(stderr, "%s: %s\n", what, strerror(rv));
}

static int print_snapshot(const cli_opts_t *inputs, FILE *out,
			  snapshot_t *previous, buff_t *buff)
{
	snapshot_t current = { 0 };
	int rv = collect_procs(&current, inputs->root,
			       inputs->use_filter ? &inputs->filter : NULL,
			       buff);
	if (rv != 0) {
		report("collect_procs", rv);
		return 1;
	}

	if (previous &&
	    clock_gettime(CLOCK_MONOTONIC, &current.sampled_at) != 0) {
		perror("clock_gettime");
		free(current.procs);
		return 1;
	}

	int result = 0;
	if (!current.matched) {
		if (!inputs->watch && !inputs->use_filter) {
			fprintf(stderr, "pid %d not found\n",
				(int)inputs->root);
		}
		result = inputs->watch ? 0 : 1;
	} else {
		rv = print_trees(out, inputs, &current, previous, buff);
		if (rv != 0) {
			report("print_trees", rv);
			result = 1;
		}
	}

	if (previous) {
		free(previous->procs);
		*previous = current;
	} else {
		free(current.procs);
	}

	return result;
}

/* Bound each frame to the current terminal size so refreshes never scroll. */
static void redraw(const char *frame, int color, locale_t display_locale)
{
	struct winsize size = { 0 };
	ioctl(STDOUT_FILENO, TIOCGWINSZ, &size);
	int rows = size.ws_row ? size.ws_row : 24;
	int cols = size.ws_col ? size.ws_col : 80;
	int row = 0, col = 0;
	mbstate_t state = { 0 };
	/* Apply the user's character encoding to display without changing regexes. */
	locale_t previous_locale = uselocale(display_locale);

	printf("\033[H\033[J");
	while (*frame && row < rows) {
		/* Renderer-generated SGR sequences take no display columns. */
		if (frame[0] == '\033' && frame[1] == '[') {
			size_t length = 2 + strspn(frame + 2, "0123456789;");
			if (frame[length] == 'm') {
				fwrite(frame, 1, length + 1, stdout);
				frame += length + 1;
				continue;
			}
		}
		if (*frame == '\n') {
			row++;
			if (row < rows) {
				putchar('\n');
			}
			col = 0;
			frame++;
		} else {
			wchar_t wc;
			/* macOS's MB_CUR_MAX ignores uselocale. */
			size_t length = mbrtowc(&wc, frame, MB_LEN_MAX, &state);
			size_t count = length;
			const char *text = frame;
			int width;
			if (length == (size_t)-1 || length == (size_t)-2) {
				state = (mbstate_t){ 0 };
				length = count = 1;
				text = "?";
				width = 1;
			} else {
				width = wcwidth(wc);
				if (width < 0 || width > cols) {
					count = 1;
					text = "?";
					width = 1;
				}
			}
			if (col + width > cols) {
				row++;
				if (row == rows) {
					break;
				}
				putchar('\n');
				col = 0;
			}
			fwrite(text, 1, count, stdout);
			col += width;
			frame += length;
		}
	}

	if (color && *frame) {
		/* Clipping may discard the reset at the end of a styled field. */
		fputs("\033[0m", stdout);
	}

	if (display_locale) {
		uselocale(previous_locale);
	}
}

static int refresh(const cli_opts_t *inputs, int terminal, snapshot_t *previous,
		   locale_t display_locale, buff_t *buff)
{
	if (!terminal) {
		return print_snapshot(inputs, stdout, previous, buff);
	}

	char *frame = NULL;
	size_t size = 0;
	FILE *out = open_memstream(&frame, &size);
	if (!out) {
		perror("open_memstream");
		return 1;
	}

	int result = print_snapshot(inputs, out, previous, buff);
	if (fclose(out) != 0) {
		perror("fclose");
		result = 1;
	}

	if (result == 0) {
		redraw(frame, inputs->color, display_locale);
	}

	free(frame);

	return result;
}

/* Read the system values that tree output uses for the whole run. */
static int read_system(cli_opts_t *inputs, buff_t *buff)
{
	proc_system_t sys;

	int rv = proc_read_system(&sys, buff);
	if (rv != 0) {
		return rv;
	}

	inputs->pid_min = sys.pid_min;
	inputs->pid_width = snprintf(NULL, 0, "%d", sys.pid_max - 1);
	if (inputs->pid_width < 3) {
		inputs->pid_width = 3;
	}

	inputs->cpu_width = snprintf(NULL, 0, "%.1f", sys.ncores * 100.0);
	inputs->mem_width = (int)strlen("1023K"); /* widest below 1024T */
	inputs->name_max = sys.name_max;

	return 0;
}

int main(int argc, char **argv)
{
	cli_opts_t inputs;
	parse_result_t parsed = parse_opts(argc, argv, &inputs);

	if (parsed == PARSE_EXIT) {
		return 0;
	}

	if (parsed == PARSE_ERROR) {
		return 2;
	}

	/* Send each frame in one write instead of one per line, so a terminal
     * never shows a refresh partly drawn. glibc ignores the size unless it is
     * given storage, and stdio still flushes that storage at exit. */
	static char output[1 << 16];
	setvbuf(stdout, output, _IOFBF, sizeof(output));

	int terminal = isatty(STDOUT_FILENO);
	const char *no_color = getenv("NO_COLOR");
	const char *term = getenv("TERM");
	inputs.color = inputs.format == FORMAT_TREE && terminal &&
		       !(no_color && *no_color) &&
		       !(term && strcmp(term, "dumb") == 0);

	locale_t display_locale = (locale_t)0;
	if (inputs.watch && terminal) {
		display_locale = newlocale(LC_CTYPE_MASK, "", (locale_t)0);
	}

	/* scratch buffer for every backend read, reused across frames */
	buff_t buff = { 0 };
	snapshot_t previous = { 0 };
	int result = 0;

	int rv = read_system(&inputs, &buff);
	if (rv != 0) {
		report("read_system", rv);
		result = 1;
	} else if (!inputs.use_filter && inputs.root < inputs.pid_min) {
		fprintf(stderr, "invalid pid: %s\n", inputs.root_arg);
		result = 2;
	}

	while (result == 0) {
		result = refresh(&inputs, inputs.watch && terminal,
				 inputs.watch && inputs.format == FORMAT_TREE ?
					 &previous :
					 NULL,
				 display_locale, &buff);

		if (fflush(stdout) != 0) {
			perror("stdout");
			result = 1;
		}

		if (result != 0 || !inputs.watch) {
			break;
		}

		struct timespec remaining = inputs.interval;
		while (nanosleep(&remaining, &remaining) != 0) {
			if (errno != EINTR) {
				perror("nanosleep");
				result = 1;
				break;
			}
		}
	}

	free(previous.procs);
	buff_free(&buff);

	if (display_locale) {
		freelocale(display_locale);
	}

	if (inputs.use_filter) {
		regfree(&inputs.filter);
	}

	return result;
}
