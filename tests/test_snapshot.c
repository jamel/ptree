#include <stdint.h>
#include <stdlib.h>

#include "snapshot.h"
#include "suites.h"
#include "test.h"

/* Overlapping roots, a missing parent and a self-parent, in scan order. */
static const proc_t roots_table[] = {
	{ .pid = 60, .ppid = 20 },
	{ .pid = 90, .ppid = 900, .matched = 1 },
	{ .pid = 40, .ppid = 20, .matched = 1 },
	{ .pid = 20, .ppid = 10 },
	{ .pid = 10, .matched = 1 },
	{ .pid = 50, .ppid = 40 },
	{ .pid = 70, .ppid = 70, .matched = 1 },
	{ .pid = 80, .ppid = 1 },
};

#define ROOTS_N (sizeof(roots_table) / sizeof(*roots_table))

/* A second free finds the snapshot zeroed, with nothing to free. */
static void test_snapshot_init_tags_and_free_zeroes(void)
{
	snapshot_t snap;
	T_OK(snapshot_init(&snap));

	T_EQ(snap.table->tag, MEM_SNAPSHOT_TABLE);
	T_EQ(snap.keys->tag, MEM_SNAPSHOT_KEYS);
	T_EQ(snap.queue->tag, MEM_SNAPSHOT_QUEUE);
	T_EQ(snap.stack->tag, MEM_SNAPSHOT_STACK);
	T_EQ(snap.commands->tag, MEM_SNAPSHOT_COMMANDS);
	T_CHECK(snap.procs == NULL);
	T_EQ(snap.n, 0);
	T_OK(buff_reserve(&snap.table, 1));
	snap.procs = (proc_t *)snap.table->data;
	snap.n = 1;

	const snapshot_t zeroed = { 0 };
	for (int i = 0; i < 2; i++) {
		snapshot_free(&snap);
		T_MEMEQ(&snap, &zeroed, sizeof(snap));
	}
}

/* Make snap a snapshot over procs, as a scan leaves it before indexing. */
static void over(proc_t *procs, size_t n, snapshot_t *snap)
{
	T_OK(snapshot_init(snap));
	snap->procs = procs;
	snap->n = n;
}

/* Make snap an indexed table over procs with each parent found, as a scan. */
static void scanned(proc_t *procs, size_t n, snapshot_t *snap)
{
	over(procs, n, snap);
	T_OK(index_procs(snap));
	find_parents(snap);
}

static const proc_t *entry(const snapshot_t *snap, pid_t pid)
{
	uint32_t index = find_proc(snap, pid);
	T_NE(index, UINT32_MAX);

	return &snap->procs[index];
}

/* The PIDs of pid's children, in link order, into out: returns the count. */
static size_t children(const snapshot_t *snap, pid_t pid, pid_t *out)
{
	size_t n = 0;

	for (size_t child = entry(snap, pid)->child; child != UINT32_MAX;
	     child = snap->procs[child].sibling) {
		out[n++] = snap->procs[child].pid;
	}

	return n;
}

/* The PIDs select_procs left in the queue, in order, into out. */
static size_t queued(const snapshot_t *snap, pid_t *out)
{
	const uint32_t *queue = (const uint32_t *)snap->queue->data;
	size_t n = snap->queue->len / sizeof(*queue);

	for (size_t i = 0; i < n; i++) {
		out[i] = snap->procs[queue[i]].pid;
	}

	return n;
}

#define T_PIDS(got, n, ...)                                  \
	do {                                                 \
		const pid_t t_want_[] = { __VA_ARGS__ };     \
		T_EQ(n, sizeof(t_want_) / sizeof(*t_want_)); \
		T_MEMEQ(got, t_want_, sizeof(t_want_));      \
	} while (0)

static void test_snapshot_index_keeps_scan_order(void)
{
	proc_t procs[] = {
		{ .pid = 30 },
		{ .pid = 10 },
		{ .pid = 20 },
	};
	snapshot_t snap;

	over(procs, 3, &snap);
	T_OK(index_procs(&snap));
	T_EQ(procs[0].pid, 30);
	T_EQ(procs[1].pid, 10);
	T_EQ(procs[2].pid, 20);

	const pid_key_t *keys = (const pid_key_t *)snap.keys->data;
	T_EQ(keys[0].pid, 10);
	T_EQ(keys[0].index, 1);
	T_EQ(keys[1].pid, 20);
	T_EQ(keys[1].index, 2);
	T_EQ(keys[2].pid, 30);
	T_EQ(keys[2].index, 0);
	snapshot_free(&snap);
}

static void test_snapshot_find(void)
{
	proc_t procs[] = {
		{ .pid = 30 },
		{ .pid = 10 },
		{ .pid = 20 },
	};
	snapshot_t snap;

	over(procs, 3, &snap);
	T_OK(index_procs(&snap));
	T_EQ(find_proc(&snap, 10), 1);
	T_EQ(find_proc(&snap, 20), 2);
	T_EQ(find_proc(&snap, 30), 0);
	T_EQ(find_proc(&snap, 15), UINT32_MAX);
	T_EQ(find_proc(&snap, 5), UINT32_MAX);
	T_EQ(find_proc(&snap, 40), UINT32_MAX);

	snap.n = 0;
	T_EQ(find_proc(&snap, 10), UINT32_MAX);
	snapshot_free(&snap);
}

/* Check that the keys are sorted and name each table entry once. */
static void check_keys(const snapshot_t *snap)
{
	const pid_key_t *keys = (const pid_key_t *)snap->keys->data;
	char *seen = calloc(snap->n + 1, 1);

	T_CHECK(seen != NULL);
	T_EQ(snap->keys->len, snap->n * sizeof(*keys));
	for (size_t k = 0; k < snap->n; k++) {
		T_CHECK(keys[k].index < snap->n);
		T_EQ(snap->procs[keys[k].index].pid, keys[k].pid);
		T_EQ(seen[keys[k].index], 0);
		seen[keys[k].index] = 1;
		if (k > 0) {
			T_CHECK(keys[k - 1].pid <= keys[k].pid);
		}
	}

	free(seen);
}

/* The PID at scan position i of n in each of the input orders. */
static pid_t pattern_pid(int pattern, size_t i, size_t n)
{
	switch (pattern) {
	case 0: /* ascending, like Linux */
		return (pid_t)(i + 1);
	case 1: /* descending */
		return (pid_t)(n - i);
	case 2: /* descending runs of ascending PIDs, like macOS */
		return (pid_t)(n - i / 4 * 4 + i % 4);
	case 3: /* shuffled */
		return (pid_t)(i * 7919 % 1009 + 1);
	default: /* duplicates, including 0 */
		return (pid_t)(i % 3);
	}
}

static void test_snapshot_index_sorts_any_order(void)
{
	static const size_t sizes[] = { 0, 1, 2, 3, 7, 1000 };
	proc_t *procs = calloc(1000, sizeof(*procs));

	T_CHECK(procs != NULL);
	for (size_t s = 0; s < sizeof(sizes) / sizeof(*sizes); s++) {
		for (int pattern = 0; pattern < 5; pattern++) {
			size_t n = sizes[s];
			for (size_t i = 0; i < n; i++) {
				procs[i] = (proc_t){
					.pid = pattern_pid(pattern, i, n),
				};
			}

			snapshot_t snap;
			over(procs, n, &snap);
			T_OK(index_procs(&snap));
			check_keys(&snap);
			snapshot_free(&snap);
		}
	}

	free(procs);
}

/* A smaller frame reuses the key buffer and never finds a dropped PID. */
static void test_snapshot_index_reuses_keys(void)
{
	proc_t procs[] = {
		{ .pid = 30 },
		{ .pid = 10 },
		{ .pid = 20 },
	};
	snapshot_t snap;

	over(procs, 3, &snap);
	T_OK(index_procs(&snap));
	const buff_t *keys = snap.keys;
	procs[0].pid = 5;
	snap.n = 2;
	T_OK(index_procs(&snap));
	T_CHECK(snap.keys == keys);
	T_EQ(find_proc(&snap, 5), 0);
	T_EQ(find_proc(&snap, 10), 1);
	T_EQ(find_proc(&snap, 20), UINT32_MAX);
	T_EQ(find_proc(&snap, 30), UINT32_MAX);
	snapshot_free(&snap);
}

static void test_snapshot_find_parents(void)
{
	proc_t procs[ROOTS_N];
	snapshot_t snap;

	memcpy(procs, roots_table, sizeof(roots_table));
	scanned(procs, ROOTS_N, &snap);
	T_EQ(entry(&snap, 70)->parent, UINT32_MAX);
	T_EQ(entry(&snap, 90)->parent, UINT32_MAX);
	T_EQ(entry(&snap, 10)->parent, UINT32_MAX);
	T_EQ(entry(&snap, 50)->parent, find_proc(&snap, 40));
	T_EQ(entry(&snap, 40)->parent, find_proc(&snap, 20));
	snapshot_free(&snap);
}

static void test_snapshot_link_orders(void)
{
	proc_t procs[] = {
		{ .pid = 30, .ppid = 10 },
		{ .pid = 20, .ppid = 10 },
		{ .pid = 40, .ppid = 10 },
		{ .pid = 10 },
	};
	snapshot_t snap;
	pid_t pids[4];

	scanned(procs, 4, &snap);
	T_OK(link_children(&snap, 0));
	T_PIDS(pids, children(&snap, 10, pids), 20, 30, 40);
	T_EQ(entry(&snap, 40)->child, UINT32_MAX);

	T_OK(link_children(&snap, 1));
	T_PIDS(pids, children(&snap, 10, pids), 30, 20, 40);

	T_OK(link_children(&snap, 0));
	T_PIDS(pids, children(&snap, 10, pids), 20, 30, 40);
	snapshot_free(&snap);
}

static void test_snapshot_select(void)
{
	proc_t procs[ROOTS_N];
	snapshot_t snap;
	pid_t pids[ROOTS_N];

	memcpy(procs, roots_table, sizeof(roots_table));
	scanned(procs, ROOTS_N, &snap);
	T_OK(link_children(&snap, 0));
	select_procs(&snap);
	for (size_t i = 0; i < ROOTS_N; i++) {
		T_EQ(procs[i].selected, procs[i].pid != 80);
	}

	T_PIDS(pids, queued(&snap, pids), 10, 40, 70, 90, 20, 50, 60);

	T_OK(link_children(&snap, 1));
	select_procs(&snap);
	T_PIDS(pids, queued(&snap, pids), 90, 40, 10, 70, 50, 20, 60);
	T_EQ(entry(&snap, 80)->selected, 0);
	snapshot_free(&snap);
}

static void test_snapshot_select_repeated_pid(void)
{
	proc_t procs[] = {
		{ .pid = 20, .ppid = 10 },
		{ .pid = 10, .matched = 1 },
		{ .pid = 20, .ppid = 10 },
		{ .pid = 30, .ppid = 20 },
	};
	snapshot_t snap;
	pid_t pids[4];

	scanned(procs, 4, &snap);
	T_OK(link_children(&snap, 1));
	select_procs(&snap);
	for (size_t i = 0; i < 4; i++) {
		T_EQ(procs[i].selected, 1);
	}

	T_PIDS(pids, queued(&snap, pids), 10, 20, 20, 30);
	snapshot_free(&snap);
}

/* Two processes that are each other's parent, as PID reuse during a scan can
 * leave them. */
static void test_snapshot_select_cycle(void)
{
	proc_t procs[] = {
		{ .pid = 10, .ppid = 20, .matched = 1 },
		{ .pid = 20, .ppid = 10 },
	};
	snapshot_t snap;
	pid_t pids[2];

	scanned(procs, 2, &snap);
	T_OK(link_children(&snap, 0));
	select_procs(&snap);
	T_EQ(entry(&snap, 10)->selected, 1);
	T_EQ(entry(&snap, 20)->selected, 1);
	T_PIDS(pids, queued(&snap, pids), 10, 20);
	snapshot_free(&snap);
}

/* Without a match, even processes an earlier selection chose are dropped. */
static void test_snapshot_select_none(void)
{
	proc_t procs[ROOTS_N];
	snapshot_t snap;

	memcpy(procs, roots_table, sizeof(roots_table));
	for (size_t i = 0; i < ROOTS_N; i++) {
		procs[i].matched = 0;
		procs[i].selected = 1;
	}

	scanned(procs, ROOTS_N, &snap);
	T_OK(link_children(&snap, 0));
	select_procs(&snap);
	for (size_t i = 0; i < ROOTS_N; i++) {
		T_EQ(procs[i].selected, 0);
	}

	T_EQ(snap.queue->len, 0);
	snapshot_free(&snap);
}

void snapshot_suite(void)
{
	T_RUN(test_snapshot_init_tags_and_free_zeroes);
	T_RUN(test_snapshot_index_keeps_scan_order);
	T_RUN(test_snapshot_find);
	T_RUN(test_snapshot_index_sorts_any_order);
	T_RUN(test_snapshot_index_reuses_keys);
	T_RUN(test_snapshot_find_parents);
	T_RUN(test_snapshot_link_orders);
	T_RUN(test_snapshot_select);
	T_RUN(test_snapshot_select_repeated_pid);
	T_RUN(test_snapshot_select_cycle);
	T_RUN(test_snapshot_select_none);
}
