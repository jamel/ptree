/*
 * Turning snapshots into text.
 */

#pragma once

#include <stddef.h>
#include <stdint.h>

#include "proc.h"
#include "snapshot.h"

typedef enum {
	FORMAT_TREE,
	FORMAT_LINES,
	FORMAT_COMMA,
} format_t;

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
