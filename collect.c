#define _POSIX_C_SOURCE 200809L

#include <string.h>

#include "collect.h"

/* memchr() from the end, since macOS lacks GNU memrchr(). */
static const char *rmemchr(const char *s, char c, size_t n)
{
	while (n > 0) {
		n--;
		if (s[n] == c) {
			return s + n;
		}
	}

	return NULL;
}

command_name_t find_command_name(const buff_t *cmdline, const char *comm,
				 size_t name_max)
{
	command_name_t name = { 0 };
	const char *data = cmdline->data;
	const size_t n = cmdline->len;
	const size_t comm_len = strlen(comm);

	for (size_t arg = 0; arg < n;) {
		size_t end = arg + strnlen(data + arg, n - arg);
		const char *slash = rmemchr(data + arg, '/', end - arg);
		size_t base = slash ? (size_t)(slash - data) + 1 : arg;

		int matched =
			comm_len > 0 && end - base >= comm_len &&
			(end - base == comm_len || comm_len == name_max) &&
			memcmp(data + base, comm, comm_len) == 0;
		if (matched) {
			return (command_name_t){ .start = base, .end = end };
		}

		if (arg == 0) {
			name = (command_name_t){ .start = base, .end = end };
		}

		arg = end + 1;
	}

	return name;
}
