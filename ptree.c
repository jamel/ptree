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

#include <errno.h>
#include <locale.h>
#include <regex.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include "collect.h"
#include "mem.h"
#include "opts.h"
#include "proc.h"
#include "render.h"
#include "snapshot.h"

static void report(const char *what, int rv)
{
	fprintf(stderr, "%s: %s\n", what, strerror(rv));
}

/*
 * Collect one frame and render it into frame: 0, or 1 after reporting why
 * not. A watch frame without matches stays empty.
 */
static int print_snapshot(proc_backend_t *backend, const cli_opts_t *opts,
			  const view_t *view, size_t name_max,
			  snapshot_t *current, const snapshot_t *previous,
			  buff_t *frame)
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

	if (view->format == FORMAT_TREE) {
		rv = read_commands(backend, name_max, current);
		if (rv != 0) {
			report("read_commands", rv);
			return 1;
		}
	}

	rv = render(view, current, previous, frame);
	if (rv != 0) {
		report("render", rv);
		return 1;
	}

	return 0;
}

/* Send a frame to stdout, bounded to the terminal's current size in terminal
 * watch mode so refreshes never scroll. */
static void refresh(const buff_t *frame, int terminal, int color,
		    locale_t display_locale)
{
	/* A reset frame still holds the last one's text, and an unused one none. */
	const char *text = frame->len ? frame->data : "";

	if (!terminal) {
		fwrite(text, 1, frame->len, stdout);
		return;
	}

	struct winsize size = { 0 };
	ioctl(STDOUT_FILENO, TIOCGWINSZ, &size);
	int rows = size.ws_row ? size.ws_row : 24;
	int cols = size.ws_col ? size.ws_col : 80;
	redraw(text, rows, cols, color, display_locale, stdout);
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
	int color = opts.format == FORMAT_TREE && terminal &&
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
	view_t view;
	buff_t frame = { 0 };
	int result = 0;

	int rv = proc_backend_open(&backend, &sys);
	if (rv != 0) {
		report("proc_backend_open", rv);
		result = 1;
	} else {
		view_init(opts.format, color, &sys, &view);
		if (!opts.use_filter && opts.root < sys.pid_min) {
			fprintf(stderr, "invalid pid: %s\n", opts.root_arg);
			result = 2;
		}
	}

	while (result == 0) {
		frame.len = 0;
		result = print_snapshot(backend, &opts, &view, sys.name_max,
					current, history ? previous : NULL,
					&frame);
		if (result == 0) {
			refresh(&frame, opts.watch && terminal, view.color,
				display_locale);
		}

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

	buff_free(&frame);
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
