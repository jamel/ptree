#define _POSIX_C_SOURCE 200809L

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>

#include "render.h"

const char *usage_color(double value, double yellow, double red)
{
	if (value >= red) {
		return "\033[31m";
	}

	if (value >= yellow) {
		return "\033[33m";
	}

	return "\033[32m";
}

void format_size(char *text, size_t size, uint64_t bytes)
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

double cpu_usage(const proc_t *proc, const snapshot_t *previous, double uptime,
		 double interval)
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
