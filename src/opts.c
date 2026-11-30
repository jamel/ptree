#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <getopt.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "opts.h"

#ifndef PTREE_VERSION
#define PTREE_VERSION "unknown"
#endif

#ifndef PTREE_GIT_COMMIT
#define PTREE_GIT_COMMIT "unknown"
#endif

#ifndef PTREE_BUILD_DATE
#define PTREE_BUILD_DATE "unknown"
#endif

parse_result_t parse_opts(int argc, char **argv, cli_opts_t *opts)
{
	/* A full getopt reset on glibc, musl and macOS, so parsing can repeat. */
	optind = 0;
	*opts = (cli_opts_t){ .interval = { .tv_sec = 5 } };

	const char *pid_arg = NULL;
	const char *pattern_arg = NULL;
	const char *interval_arg = NULL;

	static const struct option options[] = {
		{ "comma", no_argument, NULL, 'c' },
		{ "list", no_argument, NULL, 'l' },
		{ "pid", required_argument, NULL, 'p' },
		{ "filter", required_argument, NULL, 'f' },
		{ "watch", optional_argument, NULL, 'w' },
		{ "stats", no_argument, NULL, 's' },
		{ "version", no_argument, NULL, 'v' },
		{ "help", no_argument, NULL, 'h' },
		{ NULL, 0, NULL, 0 }
	};

	int opt;
	while ((opt = getopt_long(argc, argv, "clp:f:h", options, NULL)) !=
	       -1) {
		switch (opt) {
		case 'c':
			opts->format = FORMAT_COMMA;
			break;
		case 'l':
			/* -c wins in either order */
			if (opts->format == FORMAT_TREE) {
				opts->format = FORMAT_LINES;
			}
			break;
		case 'p':
			pid_arg = optarg;
			break;
		case 'f':
			pattern_arg = optarg;
			break;
		case 'w':
			opts->watch = 1;
			interval_arg = optarg;
			if (!interval_arg && optind < argc &&
			    argv[optind][0] != '-') {
				interval_arg = argv[optind++];
			}
			break;
		case 's':
			opts->stats = 1;
			break;
		case 'v':
			printf("ptree %s (%s, %s)\n"
			       "Copyright (C) 2026 Sergey Polovko <sergey@polovko.me>\n"
			       "License MIT <https://opensource.org/license/mit>\n",
			       PTREE_VERSION, PTREE_GIT_COMMIT,
			       PTREE_BUILD_DATE);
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
			       "      --stats             Report buffer allocation counts, bytes, and peak capacity to stderr at exit.\n"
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
		opts->interval.tv_sec = (time_t)seconds;
		opts->interval.tv_nsec =
			(long)((seconds - (double)opts->interval.tv_sec) * 1e9);
	}

	if (pattern_arg) {
		int error = regcomp(&opts->filter, pattern_arg,
				    REG_EXTENDED | REG_NOSUB);
		if (error != 0) {
			char message[256];
			regerror(error, &opts->filter, message,
				 sizeof(message));
			fprintf(stderr, "invalid filter: %s\n", message);
			return PARSE_ERROR;
		}
		opts->use_filter = 1;
	} else {
		char *end;
		long v = strtol(pid_arg, &end, 10);
		/* main checks the low end against the backend's pid_min. */
		if (end == pid_arg || *end != '\0' || v < 0 || v > INT32_MAX) {
			fprintf(stderr, "invalid pid: %s\n", pid_arg);
			return PARSE_ERROR;
		}
		opts->root = (pid_t)v;
		opts->root_arg = pid_arg;
	}

	return PARSE_OK;
}
