#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <stdlib.h>
#include <unistd.h>

#include "proc.h"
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

/* Scan every process and check that this one is there as utest-os. */
static void scan_finds_self(proc_backend_t *backend)
{
	bool found = false;

	T_OK(proc_scan_start(backend));
	for (;;) {
		proc_t proc = { 0 };
		int rv = proc_scan_next(backend, &proc);
		if (rv == ENOENT) {
			break;
		}

		T_OK(rv);
		if (proc.pid == getpid()) {
			T_EQ(proc.ppid, getppid());
			T_STREQ(proc.comm, "utest-os");
			found = true;
		}
	}

	T_CHECK(found);
}

static void test_macos_rescan_finds_self(void)
{
	proc_backend_t *backend;
	proc_system_t sys;

	T_OK(proc_backend_open(&backend, &sys));
	scan_finds_self(backend);
	scan_finds_self(backend);
	proc_backend_close(backend);
}

static void test_macos_read_cmdline_appends(void)
{
	proc_backend_t *backend;
	proc_system_t sys;
	T_OK(proc_backend_open(&backend, &sys));

	buff_t out = { 0 };
	T_OK(buff_reserve(&out, 3));
	memcpy(out.data, "xy", 3);
	out.len = 2;

	T_OK(proc_read_cmdline(backend, getpid(), &out));
	T_CHECK(out.len > 2);
	T_EQ(out.data[out.len], '\0');
	T_MEMEQ(out.data, "xy", 2);

	const char *arg0 = out.data + 2;
	const char *slash = strrchr(arg0, '/');
	T_STREQ(slash ? slash + 1 : arg0, "utest-os");

	buff_free(&out);
	proc_backend_close(backend);
}

void backend_suite(void)
{
	T_RUN(test_macos_procargs);
	T_RUN(test_macos_rescan_finds_self);
	T_RUN(test_macos_read_cmdline_appends);
}
