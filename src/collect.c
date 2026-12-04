#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <string.h>
#include <time.h>

#include "collect.h"

static void join_args(char *data, size_t n)
{
	char *end = data + n;
	while (data < end) {
		char *nul = memchr(data, '\0', (size_t)(end - data));
		if (!nul) {
			break;
		}
		*nul = ' ';
		data = nul + 1;
	}
}

/* Fill the table in scan order, marking the root when no filter chooses. */
static int scan(proc_backend_t *backend, const collect_query_t *query,
		snapshot_t *snap)
{
	size_t n = 0, matched = 0;

	for (;;) {
		int rv = buff_reserve(&snap->table, (n + 1) * sizeof(proc_t));
		if (rv != 0) {
			return rv;
		}

		proc_t *proc = (proc_t *)snap->table->data + n;
		*proc = (proc_t){ 0 };
		rv = proc_scan_next(backend, proc);
		if (rv == ENOENT) {
			break;
		}

		if (rv != 0) {
			return rv;
		}

		proc->matched = !query->filter && proc->pid == query->root;
		matched += (size_t)proc->matched;
		n++;
	}

	snap->procs = (proc_t *)snap->table->data;
	snap->n = n;
	snap->matched = matched;

	return 0;
}

/* Append the command line to commands, joined and NUL-terminated, and point
 * cmdline at it. Only ENOMEM is returned. */
static int read_command(proc_backend_t *backend, proc_t *proc,
			buff_t **commands)
{
	size_t start = (*commands)->len;

	/* A failed read leaves commands as it was, like an empty command line. */
	int rv = proc_read_cmdline(backend, proc->pid, commands);
	if (rv == ENOMEM) {
		return rv;
	}

	if ((*commands)->len == start) {
		return 0;
	}

	char *cmdline = (*commands)->data + start;
	size_t len = (*commands)->len - start;
	join_args(cmdline, len);
	proc->cmdline = (span_t){
		.start = start,
		.end = start + len,
	};
	(*commands)->len++;

	return 0;
}

/* Test the command line (never self's) and keep it if commands are wanted and
 * the process is matched or inside a match. Only ENOMEM is returned. */
static int visit(proc_backend_t *backend, const collect_query_t *query,
		 int inside, proc_t *proc, snapshot_t *snap)
{
	const int test = query->filter && proc->pid != query->self;
	if (!test && !(query->commands && (inside || proc->matched))) {
		return 0;
	}

	size_t top = snap->commands->len;
	int rv = read_command(backend, proc, &snap->commands);
	if (rv != 0) {
		return rv;
	}

	const span_t cmdline = proc->cmdline;
	if (test && cmdline.end > cmdline.start) {
		proc->matched = regexec(query->filter,
					snap->commands->data + cmdline.start, 0,
					NULL, 0) == 0;
		snap->matched += (size_t)proc->matched;
	}

	if (!query->commands || !(inside || proc->matched)) {
		snap->commands->len = top;
		proc->cmdline = (span_t){ 0 };
	}

	return 0;
}

/* A process on the cycle above procs[i], by Floyd's tortoise and hare. */
static size_t on_cycle(const proc_t *procs, size_t i)
{
	size_t slow = procs[i].parent;
	size_t fast = procs[slow].parent;

	while (slow != fast) {
		slow = procs[slow].parent;
		fast = procs[procs[fast].parent].parent;
	}

	return slow;
}

/* Visit each process once, parents first: breadth first from the parentless
 * ones, then from parent cycles PID reuse left. Only ENOMEM is returned. */
static int walk(proc_backend_t *backend, const collect_query_t *query,
		snapshot_t *snap)
{
	proc_t *procs = snap->procs;

	int rv = buff_reserve(&snap->stack, snap->n * sizeof(uint32_t));
	if (rv != 0) {
		return rv;
	}

	const pid_key_t *keys = (const pid_key_t *)snap->keys->data;
	uint32_t *queue = (uint32_t *)snap->stack->data;
	size_t head = 0, tail = 0;
	for (size_t k = 0; k < snap->n; k++) {
		size_t i = keys[k].index;
		if (procs[i].parent == UINT32_MAX) {
			procs[i].walked = 1;
			queue[tail++] = i;
		}
	}

	size_t next = 0; /* keys before next are walked */
	for (;;) {
		while (head < tail) {
			proc_t *proc = &procs[queue[head++]];
			/* The walk selects as it goes, for the children; a
			 * parent not visited yet is on the cycle. select_procs
			 * settles selection after. */
			int inside = proc->parent != UINT32_MAX &&
				     procs[proc->parent].selected;
			rv = visit(backend, query, inside, proc, snap);
			if (rv != 0) {
				return rv;
			}

			proc->selected = inside || proc->matched;
			for (uint32_t child = proc->child; child != UINT32_MAX;
			     child = procs[child].sibling) {
				/* A cycle leads back to where the walk began. */
				if (!procs[child].walked) {
					procs[child].walked = 1;
					queue[tail++] = child;
				}
			}
		}

		while (next < snap->n && procs[keys[next].index].walked) {
			next++;
		}

		if (next == snap->n) {
			return 0;
		}

		size_t top = on_cycle(procs, keys[next].index);
		procs[top].walked = 1;
		queue[tail++] = top;
	}
}

int collect(proc_backend_t *backend, const collect_query_t *query,
	    snapshot_t *snap)
{
	snap->procs = NULL;
	snap->n = 0;
	snap->matched = 0;
	snap->commands->len = 0;

	int rv = proc_scan_start(backend);
	if (rv != 0) {
		return rv;
	}

	rv = scan(backend, query, snap);
	if (rv != 0) {
		return rv;
	}

	/* Before the command lines, so the sampling time stays close to the
	 * usage the scan read. */
	rv = proc_uptime(backend, &snap->uptime);
	if (rv != 0) {
		return rv;
	}

	if (clock_gettime(CLOCK_MONOTONIC, &snap->sampled_at) != 0) {
		return errno;
	}

	rv = index_procs(snap);
	if (rv != 0) {
		return rv;
	}

	find_parents(snap);

	rv = link_children(snap, query->scan_order);
	if (rv != 0) {
		return rv;
	}

	if (query->filter || query->commands) {
		rv = walk(backend, query, snap);
		if (rv != 0) {
			return rv;
		}
	}

	select_procs(snap);

	return 0;
}
