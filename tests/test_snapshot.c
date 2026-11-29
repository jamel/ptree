#define _POSIX_C_SOURCE 200809L

#include "snapshot.h"
#include "suites.h"
#include "test.h"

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
	T_EQ(find_proc(procs, 3, 15), SIZE_MAX);
	T_EQ(find_proc(procs, 3, 5), SIZE_MAX);
	T_EQ(find_proc(procs, 3, 40), SIZE_MAX);
	T_EQ(find_proc(procs, 0, 10), SIZE_MAX);
}

void snapshot_suite(void)
{
	T_RUN(test_snapshot_sort_keeps_scan_order);
	T_RUN(test_snapshot_find);
}
