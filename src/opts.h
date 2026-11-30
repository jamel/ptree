/*
 * The command line.
 */

#pragma once

#include <regex.h>
#include <sys/types.h>
#include <time.h>

#include "render.h"

/* What the user typed. */
typedef struct {
	pid_t root;
	const char *root_arg; /* -p as given, for errors */
	format_t format;
	int use_filter;
	regex_t filter;
	int watch;
	int stats;
	struct timespec interval;
} cli_opts_t;

typedef enum {
	PARSE_OK,
	PARSE_EXIT,
	PARSE_ERROR,
} parse_result_t;

/*
 * Parse the command line into *opts. PARSE_EXIT means help or the version
 * was printed, and PARSE_ERROR that the error was. On PARSE_OK, the caller
 * must free filter if use_filter is set. Can be called more than once.
 */
parse_result_t parse_opts(int argc, char **argv, cli_opts_t *opts);
