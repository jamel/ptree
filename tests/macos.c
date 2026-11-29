/*
 * Run one KERN_PROCARGS2 parser case from proc_macos.c, so test_macos.py can
 * check odd buffers. argv[1] names the case; the result prints with each NUL
 * shown as '|'.
 */

#include "proc_macos.c"

#define main ptree_main
#include "ptree.c"
#undef main

#define CASE(name, argc, bytes)                  \
	{                                        \
		name,                            \
		argc,                            \
		bytes,                           \
		sizeof(bytes) - 1,               \
		sizeof(int) + sizeof(bytes) - 1, \
	}

static const struct {
	const char *name;
	int argc;
	const char *bytes; /* what follows argc */
	size_t bytes_len;
	size_t len; /* the raw buffer's length */
} cases[] = {
	CASE("normal", 2, "/bin/exec\0\0\0a\0b c\0ENV=1\0"),
	CASE("argc-zero", 0, "/bin/exec\0\0ENV=1\0"),
	CASE("short-argc", 3, "/bin/exec\0a\0b\0"),
	CASE("unterminated", 2, "/bin/exec\0a\0bc"),
	CASE("no-exec-nul", 1, "/bin/exec"),
	{ "tiny", 1, "", 0, 2 },
};

int main(int argc, char **argv)
{
	if (argc != 2) {
		return 2;
	}

	for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
		if (strcmp(argv[1], cases[i].name) != 0) {
			continue;
		}

		char raw[64];
		memcpy(raw, &cases[i].argc, sizeof(int));
		memcpy(raw + sizeof(int), cases[i].bytes, cases[i].bytes_len);

		/* A NUL just past the buffer catches a parser that reads it. */
		char *data = malloc(cases[i].len + 1);
		if (!data) {
			return 1;
		}

		memcpy(data, raw, cases[i].len);
		data[cases[i].len] = '\0';

		size_t len = procargs_args(data, cases[i].len);
		if (len > cases[i].len || data[len] != '\0') {
			return 1;
		}

		for (size_t j = 0; j < len; j++) {
			putchar(data[j] ? data[j] : '|');
		}
		putchar('\n');
		free(data);

		return 0;
	}

	return 2;
}
