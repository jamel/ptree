/*
 * Pick the name to highlight in one command line: argv[1] is the length the OS
 * truncates process names to, argv[2] the process name, and the rest the
 * arguments. The command line prints with each NUL shown as '|' and the name
 * in brackets, so test_command_name.py can check the choice.
 */

#define main ptree_main
#include "ptree.c"
#undef main

int main(int argc, char **argv)
{
	if (argc < 3) {
		return 2;
	}

	size_t name_max = strtoul(argv[1], NULL, 10);
	buff_t cmdline = { 0 };
	for (int i = 3; i < argc; i++) {
		size_t len = strlen(argv[i]) + 1;
		buff_reserve(&cmdline, cmdline.len + len);
		memcpy(cmdline.data + cmdline.len, argv[i], len);
		cmdline.len += len;
	}

	if (cmdline.len > 0) {
		cmdline.len--; /* the backends drop the last NUL */
	}

	command_name_t name = find_command_name(&cmdline, argv[2], name_max);
	for (size_t i = 0; i <= cmdline.len; i++) {
		if (i == name.start) {
			putchar('[');
		}

		if (i == name.end) {
			putchar(']');
		}

		if (i < cmdline.len) {
			putchar(cmdline.data[i] ? cmdline.data[i] : '|');
		}
	}
	putchar('\n');
	buff_free(&cmdline);

	return 0;
}
