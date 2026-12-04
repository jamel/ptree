#include <errno.h>
#include <stdint.h>

#include "snapshot.h"

int snapshot_init(snapshot_t *snap)
{
	*snap = (snapshot_t){
		.table = buff_new(MEM_SNAPSHOT_TABLE, BUFF_DEFAULT_CAP),
		.keys = buff_new(MEM_SNAPSHOT_KEYS, BUFF_DEFAULT_CAP),
		.queue = buff_new(MEM_SNAPSHOT_QUEUE, BUFF_DEFAULT_CAP),
		.stack = buff_new(MEM_SNAPSHOT_STACK, BUFF_DEFAULT_CAP),
		.commands = buff_new(MEM_SNAPSHOT_COMMANDS, BUFF_DEFAULT_CAP),
	};

	if (!snap->table || !snap->keys || !snap->queue || !snap->stack ||
	    !snap->commands) {
		snapshot_free(snap);
		return ENOMEM;
	}

	return 0;
}

void snapshot_free(snapshot_t *snap)
{
	buff_free(snap->table);
	buff_free(snap->keys);
	buff_free(snap->queue);
	buff_free(snap->stack);
	buff_free(snap->commands);
	*snap = (snapshot_t){ 0 };
}

/* Move keys[root] down the max-heap keys[0..n) to where it belongs. */
static void sift_down(pid_key_t *keys, size_t root, size_t n)
{
	pid_key_t key = keys[root];

	for (;;) {
		size_t child = 2 * root + 1;
		if (child >= n) {
			break;
		}

		if (child + 1 < n && keys[child + 1].pid > keys[child].pid) {
			child++;
		}

		if (keys[child].pid <= key.pid) {
			break;
		}

		keys[root] = keys[child];
		root = child;
	}

	keys[root] = key;
}

/* Heapsort, so sorting needs no memory and no input order is slow. */
static void sort_keys(pid_key_t *keys, size_t n)
{
	for (size_t i = n / 2; i-- > 0;) {
		sift_down(keys, i, n);
	}

	for (size_t end = n; end-- > 1;) {
		pid_key_t top = keys[0];
		keys[0] = keys[end];
		keys[end] = top;
		sift_down(keys, 0, end);
	}
}

int index_procs(snapshot_t *snap)
{
	int rv = buff_reserve(&snap->keys, snap->n * sizeof(pid_key_t));
	if (rv != 0) {
		return rv;
	}

	pid_key_t *keys = (pid_key_t *)snap->keys->data;
	for (size_t i = 0; i < snap->n; i++) {
		keys[i] = (pid_key_t){ .pid = snap->procs[i].pid, .index = i };
	}

	snap->keys->len = snap->n * sizeof(*keys);
	sort_keys(keys, snap->n);

	return 0;
}

uint32_t find_proc(const snapshot_t *snap, pid_t pid)
{
	const pid_key_t *keys = (const pid_key_t *)snap->keys->data;
	size_t low = 0, high = snap->n;

	while (low < high) {
		size_t mid = low + (high - low) / 2;
		if (keys[mid].pid < pid) {
			low = mid + 1;
		} else if (keys[mid].pid > pid) {
			high = mid;
		} else {
			return keys[mid].index;
		}
	}

	return UINT32_MAX;
}

void find_parents(snapshot_t *snap)
{
	proc_t *procs = snap->procs;

	for (size_t i = 0; i < snap->n; i++) {
		size_t parent = find_proc(snap, procs[i].ppid);
		procs[i].parent = parent == i ? UINT32_MAX : parent;
	}
}

int link_children(snapshot_t *snap, int scan_order)
{
	proc_t *procs = snap->procs;
	size_t n = snap->n;

	int rv = buff_reserve(&snap->queue, n * sizeof(uint32_t));
	if (rv != 0) {
		return rv;
	}

	const pid_key_t *keys = (const pid_key_t *)snap->keys->data;
	uint32_t *queue = (uint32_t *)snap->queue->data;
	snap->queue->len = n * sizeof(*queue);
	for (size_t i = 0; i < n; i++) {
		queue[i] = scan_order ? i : keys[i].index;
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
	uint32_t *queue = (uint32_t *)snap->queue->data;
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

	snap->queue->len = tail * sizeof(*queue);
}
