#include <stdint.h>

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

/* Make snap a sorted table over procs with each parent found, as a scan. */
static void scanned(proc_t *procs, size_t n, snapshot_t *snap)
{
	sort_procs(procs, n);
	*snap = (snapshot_t){ .procs = procs, .n = n };
	find_parents(snap);
}

static const proc_t *entry(const snapshot_t *snap, pid_t pid)
{
	uint32_t index = find_proc(snap->procs, snap->n, pid);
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
	const size_t *queue = (const size_t *)snap->queue.data;
	size_t n = snap->queue.len / sizeof(*queue);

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

static void test_snapshot_sort_keeps_scan_order(void)
{
	proc_t procs[] = {
		{ .pid = 30 },
		{ .pid = 10 },
		{ .pid = 20 },
	};

	sort_procs(procs, 3);
	T_EQ(procs[0].pid, 10);
	T_EQ(procs[1].pid, 20);
	T_EQ(procs[2].pid, 30);
	T_EQ(procs[0].order, 1);
	T_EQ(procs[1].order, 2);
	T_EQ(procs[2].order, 0);
}

static void test_snapshot_find(void)
{
	proc_t procs[] = {
		{ .pid = 10 },
		{ .pid = 20 },
		{ .pid = 30 },
	};

	T_EQ(find_proc(procs, 3, 10), 0);
	T_EQ(find_proc(procs, 3, 20), 1);
	T_EQ(find_proc(procs, 3, 30), 2);
	T_EQ(find_proc(procs, 3, 15), UINT32_MAX);
	T_EQ(find_proc(procs, 3, 5), UINT32_MAX);
	T_EQ(find_proc(procs, 3, 40), UINT32_MAX);
	T_EQ(find_proc(procs, 0, 10), UINT32_MAX);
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
	T_EQ(entry(&snap, 50)->parent, find_proc(procs, ROOTS_N, 40));
	T_EQ(entry(&snap, 40)->parent, find_proc(procs, ROOTS_N, 20));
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

	T_EQ(snap.queue.len, 0);
	snapshot_free(&snap);
}

void snapshot_suite(void)
{
	T_RUN(test_snapshot_sort_keeps_scan_order);
	T_RUN(test_snapshot_find);
	T_RUN(test_snapshot_find_parents);
	T_RUN(test_snapshot_link_orders);
	T_RUN(test_snapshot_select);
	T_RUN(test_snapshot_select_repeated_pid);
	T_RUN(test_snapshot_select_cycle);
	T_RUN(test_snapshot_select_none);
}
