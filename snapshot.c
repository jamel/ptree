#define _POSIX_C_SOURCE 200809L

#include <stdint.h>
#include <stdlib.h>

#include "snapshot.h"

static int compare_pid(const void *a, const void *b)
{
	pid_t left = ((const proc_t *)a)->pid;
	pid_t right = ((const proc_t *)b)->pid;

	return (left > right) - (left < right);
}

void sort_procs(proc_t *procs, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		procs[i].order = i;
	}

	if (n > 1) {
		qsort(procs, n, sizeof(*procs), compare_pid);
	}
}

size_t find_proc(const proc_t *procs, size_t n, pid_t pid)
{
	size_t low = 0, high = n;

	while (low < high) {
		size_t mid = low + (high - low) / 2;
		if (procs[mid].pid < pid) {
			low = mid + 1;
		} else if (procs[mid].pid > pid) {
			high = mid;
		} else {
			return mid;
		}
	}

	return SIZE_MAX;
}
