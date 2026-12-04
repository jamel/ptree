#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <unistd.h>

#include "proc.h"
#include "suites.h"
#include "test.h"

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

static void test_proc_rescan_finds_self(void)
{
	proc_backend_t *backend;
	proc_system_t sys;

	T_OK(proc_backend_open(&backend, &sys));
	scan_finds_self(backend);
	scan_finds_self(backend);
	proc_backend_close(backend);
}

static void test_proc_read_cmdline_appends(void)
{
	proc_backend_t *backend;
	proc_system_t sys;
	T_OK(proc_backend_open(&backend, &sys));

	buff_t *out = t_buff_new(MEM_UNTAGGED, 3);
	memcpy(out->data, "xy", 3);
	out->len = 2;

	T_OK(proc_read_cmdline(backend, getpid(), &out));
	T_CHECK(out->len > 2);
	T_EQ(out->data[out->len], '\0');
	T_MEMEQ(out->data, "xy", 2);

	const char *arg0 = out->data + 2;
	const char *slash = strrchr(arg0, '/');
	T_STREQ(slash ? slash + 1 : arg0, "utest-os");

	buff_free(out);
	proc_backend_close(backend);
}

void proc_suite(void)
{
	T_RUN(test_proc_rescan_finds_self);
	T_RUN(test_proc_read_cmdline_appends);
}
