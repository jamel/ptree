#include <stdint.h>
#include <stdlib.h>

#include "snapshot.h"

void snapshot_free(snapshot_t *snap)
{
	buff_free(&snap->table);
	buff_free(&snap->queue);
	buff_free(&snap->stack);
	buff_free(&snap->commands);
	*snap = (snapshot_t){ 0 };
}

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

uint32_t find_proc(const proc_t *procs, size_t n, pid_t pid)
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

	return UINT32_MAX;
}

void find_parents(snapshot_t *snap)
{
	proc_t *procs = snap->procs;

	for (size_t i = 0; i < snap->n; i++) {
		size_t parent = find_proc(procs, snap->n, procs[i].ppid);
		procs[i].parent = parent == i ? UINT32_MAX : parent;
	}
}

int link_children(snapshot_t *snap, int scan_order)
{
	proc_t *procs = snap->procs;
	size_t n = snap->n;

	int rv = buff_reserve(&snap->queue, n * sizeof(size_t));
	if (rv != 0) {
		return rv;
	}

	size_t *queue = (size_t *)snap->queue.data;
	snap->queue.len = n * sizeof(*queue);
	for (size_t i = 0; i < n; i++) {
		queue[scan_order ? procs[i].order : i] = i;
		procs[i].child = UINT32_MAX;
	}

	/* Link back to front so that each child list follows the queue. */
	for (size_t i = n; i-- > 0;) {
		size_t child = queue[i];
		size_t parent = procs[child].parent;
		procs[child].sibling = UINT32_MAX;
		if (parent != UINT32_MAX) {
			procs[child].sibling = procs[parent].child;
			procs[parent].child = child;
		}
	}

	return 0;
}

void select_procs(snapshot_t *snap)
{
	proc_t *procs = snap->procs;
	size_t *queue = (size_t *)snap->queue.data;
	size_t head = 0, tail = 0;

	for (size_t i = 0; i < snap->n; i++) {
		size_t cur = queue[i];
		procs[cur].selected = procs[cur].matched;
		if (procs[cur].selected) {
			queue[tail++] = cur;
		}
	}

	while (head < tail) {
		size_t cur = queue[head++];
		for (size_t child = procs[cur].child; child != UINT32_MAX;
		     child = procs[child].sibling) {
			if (!procs[child].selected) {
				procs[child].selected = 1;
				queue[tail++] = child;
			}
		}
	}

	snap->queue.len = tail * sizeof(*queue);
}
