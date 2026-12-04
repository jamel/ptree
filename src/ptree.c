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
#include <fcntl.h>
#include <locale.h>
#include <poll.h>
#include <regex.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <time.h>
#include <unistd.h>

#include "collect.h"
#include "mem.h"
#include "opts.h"
#include "proc.h"
#include "render.h"
#include "snapshot.h"
#include "terminal.h"

static volatile sig_atomic_t stop_signal;

/* Record the first stop request and point stdout at /dev/null, so stdio can
 * finish a write whose pipe reader is paused or gone. open, dup2 and close are
 * async-signal-safe; cleanup and the report still run in main. */
static void request_stop(int signum)
{
	if (stop_signal) {
		return;
	}

	int saved_errno = errno;
	stop_signal = signum;
	int null = open("/dev/null", O_WRONLY);
	if (null >= 0 && null != STDOUT_FILENO) {
		dup2(null, STDOUT_FILENO);
		close(null);
	}
	errno = saved_errno;
}

/* Stop through normal cleanup on these, leaving alone any the parent ignored.
 * Without SA_RESTART, because POSIX leaves it implementation-defined whether
 * pselect restarts and so sleeps through the request. */
static int catch_stop_signals(sigset_t *signals)
{
	static const int signums[] = { SIGINT, SIGTERM, SIGPIPE };
	size_t count = sizeof(signums) / sizeof(signums[0]);

	sigemptyset(signals);
	for (size_t i = 0; i < count; i++) {
		sigaddset(signals, signums[i]);
	}

	struct sigaction action = {
		.sa_handler = request_stop,
		.sa_mask = *signals,
	};
	for (size_t i = 0; i < count; i++) {
		struct sigaction inherited;
		if (sigaction(signums[i], NULL, &inherited) != 0) {
			return errno;
		}
		if (inherited.sa_handler == SIG_IGN) {
			continue;
		}
		if (sigaction(signums[i], &action, NULL) != 0) {
			return errno;
		}
	}
	return 0;
}

/* Sleep for the interval unless a stop is requested first. */
static int wait_interval(struct timespec interval, const sigset_t *signals)
{
	/* Block before checking the flag; pselect atomically unblocks while
	 * waiting so a stop request cannot be slept through. */
	sigset_t previous;
	if (sigprocmask(SIG_BLOCK, signals, &previous) != 0) {
		return errno;
	}
	int rv = 0;
	if (!stop_signal &&
	    pselect(0, NULL, NULL, NULL, &interval, &previous) < 0 &&
	    errno != EINTR) {
		rv = errno;
	}
	if (sigprocmask(SIG_SETMASK, &previous, NULL) != 0 && rv == 0) {
		rv = errno;
	}
	return rv;
}

/*
 * A stop points stdout at /dev/null, which drops the rest of a frame it cuts
 * short, SYNC_END included, and the terminal decides how long to wait for
 * one before it shows anything again. Open the terminal once more, without
 * blocking and without touching the flags the shell shares with stdout, to
 * restore the cursor and end the frame after a stop: -1 if it can't be opened.
 */
static int open_terminal(void)
{
	const char *path = ttyname(STDOUT_FILENO);

	return path ? open(path, O_WRONLY | O_NOCTTY | O_NONBLOCK) : -1;
}

/* Show the cursor and end any interrupted frame, giving up once the terminal
 * takes nothing for a second, as when its output is paused. */
static void restore_terminal(int terminal_fd)
{
	const char *text = SGR_RESET SHOW_CURSOR SYNC_END;
	size_t len = strlen(text);

	while (len > 0) {
		struct pollfd ready = { .fd = terminal_fd, .events = POLLOUT };
		if (poll(&ready, 1, 1000) <= 0) {
			return;
		}

		ssize_t written = write(terminal_fd, text, len);
		if (written <= 0) {
			return;
		}

		text += written;
		len -= (size_t)written;
	}
}

static void report(const char *what, int rv)
{
	fprintf(stderr, "%s: %s\n", what, strerror(rv));
}

/*
 * Collect one frame and render it into *frame: 0, or 1 after reporting why
 * not. A watch frame without matches stays empty.
 */
static int print_snapshot(proc_backend_t *backend, const cli_opts_t *opts,
			  const view_t *view, snapshot_t *current,
			  const snapshot_t *previous, buff_t **frame)
{
	const collect_query_t query = {
		.root = opts->root,
		.filter = opts->use_filter ? &opts->filter : NULL,
		.self = getpid(),
		.commands = view->format == FORMAT_TREE,
		.scan_order = view->format != FORMAT_TREE,
	};
	int rv = collect(backend, &query, current);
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

	if (opts.stats) {
		mem_stats_init(1);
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
	buff_t *frame = NULL;
	int result = 0;
	sigset_t stop_signals;

	int rv = catch_stop_signals(&stop_signals);
	if (rv != 0) {
		report("sigaction", rv);
		result = 1;
	}

	if (result == 0) {
		rv = snapshot_init(current);
		if (rv == 0 && history) {
			rv = snapshot_init(previous);
		}

		if (rv != 0) {
			report("snapshot_init", rv);
			result = 1;
		}
	}

	if (result == 0) {
		if (!(frame = buff_new(MEM_FRAME, BUFF_DEFAULT_CAP))) {
			report("buff_new", ENOMEM);
			result = 1;
		} else if ((rv = proc_backend_open(&backend, &sys)) != 0) {
			report("proc_backend_open", rv);
			result = 1;
		} else {
			view_init(opts.format, color, &sys, &view);
			if (!opts.use_filter && opts.root < sys.pid_min) {
				fprintf(stderr, "invalid pid: %s\n",
					opts.root_arg);
				result = 2;
			}
		}
	}

	int terminal_fd = -1;
	if (result == 0 && opts.watch && terminal) {
		terminal_fd = open_terminal();
		/* Hide only when cleanup can still reach the terminal after a stop. */
		if (terminal_fd >= 0) {
			fputs(HIDE_CURSOR, stdout);
		}
	}

	while (result == 0 && !stop_signal) {
		frame->len = 0;
		result = print_snapshot(backend, &opts, &view, current,
					history ? previous : NULL, &frame);
		if (result == 0 && !stop_signal) {
			refresh(frame, opts.watch && terminal, view.color,
				display_locale);
		}

		/* A stop discards the rest of the frame, so a write it
		 * interrupted is expected to fail. */
		if ((fflush(stdout) != 0 || ferror(stdout)) && !stop_signal) {
			perror("stdout");
			result = 1;
		}

		if (result != 0 || !opts.watch || stop_signal) {
			break;
		}

		if (history) {
			snapshot_t *last = current;
			current = previous;
			previous = last;
		}

		rv = wait_interval(opts.interval, &stop_signals);
		if (rv != 0) {
			report("wait_interval", rv);
			result = 1;
		}
	}

	if (terminal_fd >= 0) {
		restore_terminal(terminal_fd);
		close(terminal_fd);
	}

	buff_free(frame);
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

	if (opts.stats) {
		mem_stats_print(stderr);
		fflush(stderr);
	}

	if (stop_signal) {
		/* Preserve the interrupted exit status after reporting. */
		signal(stop_signal, SIG_DFL);
		raise(stop_signal);
		return 128 + stop_signal;
	}

	return result;
}
