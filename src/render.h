/*
 * Turning snapshots into text, and drawing that text on a terminal. Nothing
 * here reads the system.
 */

#pragma once

#include <locale.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "mem.h"
#include "proc.h"
#include "snapshot.h"

typedef enum {
	FORMAT_TREE,
	FORMAT_LINES,
	FORMAT_COMMA,
} format_t;

/* How to show the snapshots, fixed for the whole run. */
typedef struct {
	format_t format;
	int color;
	int pid_width;
	int cpu_width;
	int mem_width;
	uint8_t name_max; /* the name length the OS truncates comm to */
} view_t;

/* Fix the output style and the column widths for the whole run. */
void view_init(format_t format, int color, const proc_system_t *sys,
	       view_t *view);

/*
 * Pick the part of a command line of len bytes, its arguments joined by
 * spaces, to highlight: a word whose basename is comm, or else the first
 * word's basename, when a process has renamed itself or set its own argv[0].
 * The OS may truncate comm to name_max bytes.
 */
span_t find_command_name(const char *cmdline, size_t len, const char *comm,
			 uint8_t name_max);

/*
 * Append the selected processes to *frame, which may move as it grows: a tree
 * of the matched processes whose parent isn't selected, or the PIDs in
 * current's queue, which collect leaves in scan order for a list. Uses
 * current's queue and stack: 0 or ENOMEM.
 */
int render(const view_t *view, snapshot_t *current, const snapshot_t *previous,
	   buff_t **frame);

/* Synchronized output: a terminal that supports it shows nothing drawn after
 * SYNC_BEGIN until SYNC_END, and one that doesn't ignores both. */
#define SYNC_BEGIN "\033[?2026h"
#define SYNC_END "\033[?2026l"

/*
 * Draw frame from the top-left, clipped to rows x cols, into out between
 * SYNC_BEGIN and SYNC_END, over what the screen shows and erasing only the
 * cells it leaves uncovered. Characters are measured in display_locale when
 * it is set, and the caller's locale is restored afterwards.
 */
void redraw(const char *frame, int rows, int cols, int color,
	    locale_t display_locale, FILE *out);

/*
 * Format a byte count in 1024-based units as ls -h does: no suffix below 1K,
 * one decimal below 10, and whole numbers above. A value that would round to
 * 1024 takes the next unit, so sizes below 1024T fit in five columns.
 */
void format_size(char *text, size_t size, uint64_t bytes);

/* The SGR color for a usage value: green below yellow, yellow below red, and
 * red from red up. */
const char *usage_color(double value, double yellow, double red);

/*
 * A process's CPU percentage: over the interval since previous when previous
 * holds the same process, or else over its lifetime. Only called for
 * processes whose usage is readable.
 */
double cpu_usage(const proc_t *proc, const snapshot_t *previous, double uptime,
		 double interval);
