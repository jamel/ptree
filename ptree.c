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
#include <limits.h>
#include <locale.h>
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

#include "collect.h"
#include "mem.h"
#include "opts.h"
#include "proc.h"
#include "render.h"
#include "snapshot.h"

/* --- Scanning processes ------------------------------------------------- */

/* Read a command line into buff with its arguments joined by spaces, leaving
 * its length in buff->len. */
static int read_cmdline(proc_backend_t *backend, pid_t pid, buff_t *buff,
			const char *comm, size_t name_max, command_name_t *name)
{
	buff->len = 0;

	int rv = proc_read_cmdline(backend, pid, buff);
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
static int matches_filter(proc_backend_t *backend, pid_t pid,
			  const regex_t *filter, buff_t *buff)
{
	int rv = read_cmdline(backend, pid, buff, NULL, 0, NULL);
	if (rv != 0 || !*buff->data) {
		return 0;
	}

	return regexec(filter, buff->data, 0, NULL, 0) == 0;
}

/* Scan the processes into a table sorted by PID, selecting the root or filter
 * matches. */
static int collect_procs(proc_backend_t *backend, snapshot_t *out, pid_t root,
			 const regex_t *filter, buff_t *buff)
{
	int rv = proc_scan_start(backend);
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
		rv = proc_scan_next(backend, proc);
		if (rv != 0) {
			break;
		}

		if (filter) {
			/* ptree's own arguments contain the pattern. */
			proc->selected = proc->pid != self &&
					 matches_filter(backend, proc->pid,
							filter, buff);
		} else {
			proc->selected = proc->pid == root;
		}
		matched += (size_t)proc->selected;
		n++;
	}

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

/* Render the tree under each root. print_trees has linked every child list. */
static int print_forest(proc_backend_t *backend, FILE *out,
			const cli_opts_t *opts, const snapshot_t *current,
			const snapshot_t *previous, const size_t *roots,
			size_t nroots, buff_t *buff)
{
	const proc_t *procs = current->procs;
	int color = opts->color;
	double uptime;

	int rv = proc_uptime(backend, &uptime);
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
		opts->pid_width, "PID", opts->cpu_width, "%CPU",
		opts->mem_width, "RSS", "COMMAND", reset);

	size_t depth = 0, root = 0;
	for (size_t cur = nroots ? roots[0] : SIZE_MAX; cur != SIZE_MAX;) {
		const proc_t *proc = &procs[cur];
		command_name_t name = { 0 };
		rv = read_cmdline(backend, proc->pid, buff, proc->comm,
				  opts->name_max, color ? &name : NULL);
		int readable = (rv == 0);
		fprintf(out, "%s%*d%s ", color ? "\033[36m" : "",
			opts->pid_width, (int)proc->pid, reset);
		if (proc->usage_hidden) {
			fprintf(out, "%*s %*s ", opts->cpu_width, "-",
				opts->mem_width, "-");
		} else {
			double cpu =
				cpu_usage(proc, previous, uptime, interval);
			uint64_t bytes = proc->rss_bytes;
			char rss[16];
			format_size(rss, sizeof(rss), bytes);
			fprintf(out, "%s%*.1f%s %s%*s%s ",
				color ? usage_color(cpu, 50, 90) : "",
				opts->cpu_width, cpu, reset,
				color ? usage_color((double)bytes, 100 << 20,
						    1 << 30) :
					"",
				opts->mem_width, rss, reset);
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
static int print_trees(proc_backend_t *backend, FILE *out,
		       const cli_opts_t *opts, snapshot_t *current,
		       const snapshot_t *previous, buff_t *buff)
{
	proc_t *procs = current->procs;
	size_t n = current->n;
	int tree = opts->format == FORMAT_TREE;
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
		result = print_forest(backend, out, opts, current, previous,
				      queue, nroots, buff);
	} else {
		char separator = opts->format == FORMAT_COMMA ? ',' : '\n';
		for (size_t i = 0; i < tail; i++) {
			fprintf(out, "%d", (int)procs[queue[i]].pid);
			fputc(i + 1 < tail ? separator : '\n', out);
		}
	}

	free(queue);

	return result;
}

/* --- Frames and main loop ----------------------------------------------- */

static void report(const char *what, int rv)
{
	fprintf(stderr, "%s: %s\n", what, strerror(rv));
}

static int print_snapshot(proc_backend_t *backend, const cli_opts_t *opts,
			  FILE *out, snapshot_t *previous, buff_t *buff)
{
	snapshot_t current = { 0 };
	int rv = collect_procs(backend, &current, opts->root,
			       opts->use_filter ? &opts->filter : NULL, buff);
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
		if (!opts->watch && !opts->use_filter) {
			fprintf(stderr, "pid %d not found\n", (int)opts->root);
		}
		result = opts->watch ? 0 : 1;
	} else {
		rv = print_trees(backend, out, opts, &current, previous, buff);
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

static int refresh(proc_backend_t *backend, const cli_opts_t *opts,
		   int terminal, snapshot_t *previous, locale_t display_locale,
		   buff_t *buff)
{
	if (!terminal) {
		return print_snapshot(backend, opts, stdout, previous, buff);
	}

	char *frame = NULL;
	size_t size = 0;
	FILE *out = open_memstream(&frame, &size);
	if (!out) {
		perror("open_memstream");
		return 1;
	}

	int result = print_snapshot(backend, opts, out, previous, buff);
	if (fclose(out) != 0) {
		perror("fclose");
		result = 1;
	}

	if (result == 0) {
		redraw(frame, opts->color, display_locale);
	}

	free(frame);

	return result;
}

/* Keep the system values that tree output uses for the whole run. */
static void read_system(const proc_system_t *sys, cli_opts_t *opts)
{
	opts->pid_min = sys->pid_min;
	opts->pid_width = snprintf(NULL, 0, "%d", sys->pid_max - 1);
	if (opts->pid_width < 3) {
		opts->pid_width = 3;
	}

	opts->cpu_width = snprintf(NULL, 0, "%.1f", sys->ncores * 100.0);
	opts->mem_width = (int)strlen("1023K"); /* widest below 1024T */
	opts->name_max = sys->name_max;
}

int main(int argc, char **argv)
{
	cli_opts_t opts;
	parse_result_t parsed = parse_opts(argc, argv, &opts);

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
	opts.color = opts.format == FORMAT_TREE && terminal &&
		     !(no_color && *no_color) &&
		     !(term && strcmp(term, "dumb") == 0);

	locale_t display_locale = (locale_t)0;
	if (opts.watch && terminal) {
		display_locale = newlocale(LC_CTYPE_MASK, "", (locale_t)0);
	}

	/* scratch buffer for command lines, reused across frames */
	buff_t buff = { 0 };
	snapshot_t previous = { 0 };
	proc_backend_t *backend = NULL;
	proc_system_t sys;
	int result = 0;

	int rv = proc_backend_open(&backend, &sys);
	if (rv != 0) {
		report("proc_backend_open", rv);
		result = 1;
	} else {
		read_system(&sys, &opts);
		if (!opts.use_filter && opts.root < opts.pid_min) {
			fprintf(stderr, "invalid pid: %s\n", opts.root_arg);
			result = 2;
		}
	}

	while (result == 0) {
		result = refresh(backend, &opts, opts.watch && terminal,
				 opts.watch && opts.format == FORMAT_TREE ?
					 &previous :
					 NULL,
				 display_locale, &buff);

		if (fflush(stdout) != 0) {
			perror("stdout");
			result = 1;
		}

		if (result != 0 || !opts.watch) {
			break;
		}

		struct timespec remaining = opts.interval;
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

	if (backend) {
		proc_backend_close(backend);
	}

	if (display_locale) {
		freelocale(display_locale);
	}

	if (opts.use_filter) {
		regfree(&opts.filter);
	}

	return result;
}
