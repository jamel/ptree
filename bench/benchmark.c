#define _POSIX_C_SOURCE 200809L

#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "mem.h"
#include "proc.h"
#include "render.h"
#include "snapshot.h"

#define SYNTHETIC_PID 100000000

static double milliseconds(struct timespec start, struct timespec end)
{
	return (end.tv_sec - start.tv_sec) * 1000.0 +
	       (end.tv_nsec - start.tv_nsec) / 1e6;
}

int main(int argc, char **argv)
{
	if (argc < 3) {
		return 2;
	}

	const char *mode = argv[1];
	const char *scenario = argc > 3 ? argv[3] : "balanced";
	size_t n = strtoul(argv[2], NULL, 10);
	if (!n || n > 1000000) {
		return 2;
	}

	FILE *sink = fopen("/dev/null", "w");
	proc_t *procs = calloc(n, sizeof(*procs));
	proc_t *old = calloc(n, sizeof(*old));
	if (!sink || !procs || !old) {
		return 1;
	}

	for (size_t i = 0; i < n; i++) {
		pid_t ppid = i ? SYNTHETIC_PID + (pid_t)((i - 1) / 2) : 0;
		if (strcmp(scenario, "wide") == 0) {
			ppid = i ? SYNTHETIC_PID : 0;
		} else if (strcmp(scenario, "deep") == 0) {
			ppid = i ? SYNTHETIC_PID + (pid_t)i - 1 : 0;
		} else if (strcmp(scenario, "forest") == 0) {
			ppid = 0;
		}

		procs[i] = (proc_t){
			.pid = SYNTHETIC_PID + (pid_t)i,
			.ppid = ppid,
			.matched = ppid == 0 ||
				   strcmp(scenario, "overlap") == 0,
			.start_ns = 1,
			.utime_ns = 1000000000ULL,
		};
		strcpy(procs[i].comm, "benchmark");
		old[i] = procs[i];
	}

	snapshot_t current;
	snapshot_t previous;
	if (snapshot_init(&current) != 0 || snapshot_init(&previous) != 0) {
		return 1;
	}

	current.procs = procs;
	current.n = n;
	current.sampled_at = (struct timespec){ .tv_sec = 2 };
	previous.procs = old;
	previous.n = n;
	previous.sampled_at = (struct timespec){ .tv_sec = 1 };

	proc_t self = { .pid = getpid() };
	buff_t *buff = buff_new(MEM_UNTAGGED, BUFF_DEFAULT_CAP);
	buff_t *frame = buff_new(MEM_FRAME, BUFF_DEFAULT_CAP);
	if (!buff || !frame) {
		return 1;
	}

	strcpy(self.comm, "benchmark");

	proc_backend_t *backend;
	proc_system_t sys;
	int rv = proc_backend_open(&backend, &sys);
	if (rv != 0) {
		return 1;
	}

	view_t view;
	view_init(strcmp(mode, "list") == 0 ? FORMAT_LINES : FORMAT_TREE, 0,
		  &sys, &view);

	rv = proc_uptime(backend, &current.uptime);
	if (rv != 0) {
		return 1;
	}

	rv = index_procs(&previous);
	if (rv != 0) {
		return 1;
	}

	int commands = strcmp(mode, "commands") == 0 ||
		       strcmp(mode, "commands-color") == 0;
	int display = strcmp(mode, "redraw") == 0;
	if (display && !freopen("/dev/null", "w", stdout)) {
		return 1;
	}

	struct timespec start, end;
	clock_gettime(CLOCK_MONOTONIC, &start);
	int result = 0;

	if (commands) {
		int color = strcmp(mode, "commands-color") == 0;
		for (size_t i = 0; i < n && result == 0; i++) {
			buff->len = 0;
			result = proc_read_cmdline(backend, self.pid, &buff);
			/* Join the arguments, as collect does. */
			if (result == 0) {
				char *at = buff->data;
				char *end = at + buff->len;
				while (at < end) {
					char *nul = memchr(at, '\0',
							   (size_t)(end - at));
					if (!nul) {
						break;
					}
					*nul = ' ';
					at = nul + 1;
				}
			}

			if (result == 0 && color) {
				find_command_name(buff->data, buff->len,
						  self.comm, sys.name_max);
			}
		}
	} else if (display) {
		locale_t display_locale =
			newlocale(LC_CTYPE_MASK, "", (locale_t)0);
		for (size_t i = 0; i < n; i++) {
			redraw("\033[1mPID %CPU %MEM COMMAND\033[0m\n"
			       "123 0.0 0.0 /path/é界é --argument\n",
			       24, 80, 1, display_locale, stdout);
		}
		if (display_locale) {
			freelocale(display_locale);
		}
	} else if (strcmp(mode, "list") == 0 || strcmp(mode, "tree") == 0 ||
		   strcmp(mode, "watch") == 0) {
		result = index_procs(&current);
		if (result == 0) {
			find_parents(&current);
			result = link_children(&current,
					       strcmp(mode, "list") == 0);
		}

		if (result == 0) {
			select_procs(&current);
			result = render(&view, &current,
					strcmp(mode, "watch") == 0 ? &previous :
								     NULL,
					&frame);
		}

		if (result == 0) {
			fwrite(frame->data, 1, frame->len, sink);
		}
	} else {
		result = 2;
	}

	fflush(sink);

	if (display) {
		fflush(stdout);
	}

	/* stdout is the redraw sink; timings always use stderr. */
	clock_gettime(CLOCK_MONOTONIC, &end);
	fprintf(stderr, "%.6f\n", milliseconds(start, end));

	fclose(sink);
	buff_free(buff);
	buff_free(frame);
	snapshot_free(&current);
	snapshot_free(&previous);
	proc_backend_close(backend);
	free(procs);
	free(old);

	return result != 0;
}
