#define _POSIX_C_SOURCE 200809L

#include <stdlib.h>

#include "proc_macos.h"
#include "suites.h"
#include "test.h"

#define CASE(name, argc, bytes, want)            \
	{                                        \
		name,                            \
		argc,                            \
		bytes,                           \
		sizeof(bytes) - 1,               \
		sizeof(int) + sizeof(bytes) - 1, \
		want,                            \
	}

static const struct {
	const char *name;
	int argc;
	const char *bytes; /* what follows argc */
	size_t bytes_len;
	size_t len; /* the raw buffer's length */
	const char *want; /* each NUL shown as '|' */
} cases[] = {
	CASE("normal", 2, "/bin/exec\0\0\0a\0b c\0ENV=1\0", "a|b c"),
	CASE("argc-zero", 0, "/bin/exec\0\0ENV=1\0", ""),
	CASE("short-argc", 3, "/bin/exec\0a\0b\0", "a|b"),
	CASE("unterminated", 2, "/bin/exec\0a\0bc", "a"),
	CASE("no-exec-nul", 1, "/bin/exec", ""),
	{ "tiny", 1, "", 0, 2, "" },
};

static void test_macos_procargs(void)
{
	for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
		char raw[64];
		memcpy(raw, &cases[i].argc, sizeof(int));
		memcpy(raw + sizeof(int), cases[i].bytes, cases[i].bytes_len);

		/* A NUL just past the buffer catches a parser that reads it. */
		char *data = malloc(cases[i].len + 1);
		T_CHECK(data != NULL);
		memcpy(data, raw, cases[i].len);
		data[cases[i].len] = '\0';

		size_t len = procargs_args(data, cases[i].len);
		T_CHECK(len <= cases[i].len);
		T_EQ(data[len], '\0');
		for (size_t j = 0; j < len; j++) {
			if (!data[j]) {
				data[j] = '|';
			}
		}

		if (strcmp(data, cases[i].want) != 0) {
			T_FAIL("%s: got \"%s\", want \"%s\"", cases[i].name,
			       data, cases[i].want);
		}

		free(data);
	}
}

void backend_suite(void)
{
	T_RUN(test_macos_procargs);
}
