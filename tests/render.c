/*
 * Render one controlled tree row: argv[1] is the CPU percentage and argv[2]
 * the RSS in MiB, so test_tree.py can check usage colors without burning CPU
 * or allocating memory.
 */

#define main ptree_main
#include "ptree.c"
#undef main

int main(int argc, char **argv)
{
	if (argc != 3) {
		return 2;
	}

	proc_t old = { .pid = getpid(), .selected = 1, .start_ns = 1 };
	proc_t proc = old;
	proc.utime_ns = 1000000000ULL * strtoul(argv[1], NULL, 10);
	proc.rss_bytes = (unsigned long long)strtoul(argv[2], NULL, 10) << 20;
	snapshot_t previous = {
		.procs = &old,
		.n = 1,
		.sampled_at = { .tv_sec = 1 },
	};
	snapshot_t current = {
		.procs = &proc,
		.n = 1,
		.sampled_at = { .tv_sec = 101 },
	};
	buff_t buff = { 0 };
	cli_opts_t inputs = { .format = FORMAT_TREE, .color = 1 };
	if (read_system(&inputs, &buff) != 0) {
		return 2;
	}

	int result = print_trees(stdout, &inputs, &current, &previous, &buff);
	free(buff.data);

	return result;
}
