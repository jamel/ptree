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

/* Render the tree under each root, from the child lists linked in PID order. */
static int print_forest(FILE *out, const cli_opts_t *opts, snapshot_t *current,
			const snapshot_t *previous, const size_t *roots,
			size_t nroots)
{
	const proc_t *procs = current->procs;
	int color = opts->color;

	double interval = 0;
	if (previous && previous->procs) {
		interval = (double)(current->sampled_at.tv_sec -
				    previous->sampled_at.tv_sec) +
			   (current->sampled_at.tv_nsec -
			    previous->sampled_at.tv_nsec) /
				   1e9;
	}

	int rv = buff_reserve(&current->stack, current->n * sizeof(size_t));
	if (rv != 0) {
		return rv;
	}

	size_t *ancestors = (size_t *)current->stack.data;

	const char *reset = color ? "\033[0m" : "";
	fprintf(out, "%s%*s %*s %*s %s%s\n", color ? "\033[1m" : "",
		opts->pid_width, "PID", opts->cpu_width, "%CPU",
		opts->mem_width, "RSS", "COMMAND", reset);

	size_t depth = 0, root = 0;
	for (size_t cur = nroots ? roots[0] : SIZE_MAX; cur != SIZE_MAX;) {
		const proc_t *proc = &procs[cur];
		fprintf(out, "%s%*d%s ", color ? "\033[36m" : "",
			opts->pid_width, (int)proc->pid, reset);
		if (proc->usage_hidden) {
			fprintf(out, "%*s %*s ", opts->cpu_width, "-",
				opts->mem_width, "-");
		} else {
			double cpu = cpu_usage(proc, previous, current->uptime,
					       interval);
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
		if (proc->cmdline_len) {
			print_command(out,
				      current->commands.data + proc->cmdline,
				      proc->cmdline_len, proc->name, color);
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

	return 0;
}

/*
 * Print what collect selected: a tree of the matched processes whose parent
 * isn't selected, or a list in scan order, relinked so that descendants follow
 * the same order.
 */
static int print_trees(FILE *out, const cli_opts_t *opts, snapshot_t *current,
		       const snapshot_t *previous)
{
	proc_t *procs = current->procs;

	if (opts->format == FORMAT_TREE) {
		size_t *roots = (size_t *)current->queue.data;
		size_t nroots = 0;
		for (size_t i = 0; i < current->n; i++) {
			size_t parent = procs[i].parent;
			if (procs[i].matched &&
			    (parent == SIZE_MAX || !procs[parent].selected)) {
				roots[nroots++] = i;
			}
		}

		current->queue.len = nroots * sizeof(*roots);

		return print_forest(out, opts, current, previous, roots,
				    nroots);
	}

	int rv = link_children(current, 1);
	if (rv != 0) {
		return rv;
	}

	select_procs(current);

	const size_t *queue = (const size_t *)current->queue.data;
	size_t n = current->queue.len / sizeof(*queue);
	char separator = opts->format == FORMAT_COMMA ? ',' : '\n';
	for (size_t i = 0; i < n; i++) {
		fprintf(out, "%d", (int)procs[queue[i]].pid);
		fputc(i + 1 < n ? separator : '\n', out);
	}

	return 0;
}

/* --- Frames and main loop ----------------------------------------------- */

static void report(const char *what, int rv)
{
	fprintf(stderr, "%s: %s\n", what, strerror(rv));
}

static int print_snapshot(proc_backend_t *backend, const cli_opts_t *opts,
			  FILE *out, snapshot_t *current,
			  const snapshot_t *previous)
{
	int rv = collect(backend, opts->root,
			 opts->use_filter ? &opts->filter : NULL, current);
	if (rv != 0) {
		report("collect", rv);
		return 1;
	}

	if (!current->matched) {
		if (!opts->watch && !opts->use_filter) {
			fprintf(stderr, "pid %d not found\n", (int)opts->root);
		}

		return opts->watch ? 0 : 1;
	}

	if (opts->format == FORMAT_TREE) {
		rv = read_commands(backend, opts->name_max, current);
		if (rv != 0) {
			report("read_commands", rv);
			return 1;
		}
	}

	rv = print_trees(out, opts, current, previous);
	if (rv != 0) {
		report("print_trees", rv);
		return 1;
	}

	return 0;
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
		   int terminal, snapshot_t *current,
		   const snapshot_t *previous, locale_t display_locale)
{
	if (!terminal) {
		return print_snapshot(backend, opts, stdout, current, previous);
	}

	char *frame = NULL;
	size_t size = 0;
	FILE *out = open_memstream(&frame, &size);
	if (!out) {
		perror("open_memstream");
		return 1;
	}

	int result = print_snapshot(backend, opts, out, current, previous);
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

	/* Tree watch frames swap the two, keeping the last one for CPU deltas. */
	snapshot_t snapshots[2] = { 0 };
	snapshot_t *current = &snapshots[0];
	snapshot_t *previous = &snapshots[1];
	int history = opts.watch && opts.format == FORMAT_TREE;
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
				 current, history ? previous : NULL,
				 display_locale);

		if (fflush(stdout) != 0) {
			perror("stdout");
			result = 1;
		}

		if (result != 0 || !opts.watch) {
			break;
		}

		if (history) {
			snapshot_t *last = current;
			current = previous;
			previous = last;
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

	snapshot_free(&snapshots[0]);
	snapshot_free(&snapshots[1]);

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
