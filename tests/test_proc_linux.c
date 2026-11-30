#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include "proc_linux.h"
#include "suites.h"
#include "test.h"

#define STAT_LINE(rss)                                                      \
	"42 (a (b) c) S 7 42 42 0 -1 4194304 0 0 0 0 300 200 0 0 20 0 1 0 " \
	"5000 1000000 " rss "\n"

static void put_dir(const char *root, const char *path)
{
	char full[1024];
	snprintf(full, sizeof(full), "%s/%s", root, path);
	if (mkdir(full, 0755) != 0) {
		int rv = errno;
		T_FAIL("mkdir(%s): %s", full, strerror(rv));
	}
}

static void put_file(const char *root, const char *path, const char *data,
		     size_t len)
{
	char full[1024];
	snprintf(full, sizeof(full), "%s/%s", root, path);
	FILE *file = fopen(full, "w");
	if (!file) {
		int rv = errno;
		T_FAIL("fopen(%s): %s", full, strerror(rv));
	}

	T_EQ(fwrite(data, 1, len, file), len);
	T_CHECK(fclose(file) == 0);
}

static void put_text(const char *root, const char *path, const char *text)
{
	put_file(root, path, text, strlen(text));
}

/* A <pid> directory whose stat holds a valid line with that parent. */
static void put_process(const char *root, int pid, int ppid)
{
	char path[64];
	char line[256];

	snprintf(path, sizeof(path), "%d", pid);
	put_dir(root, path);
	snprintf(path, sizeof(path), "%d/stat", pid);
	snprintf(line, sizeof(line),
		 "%d (proc) S %d 0 0 0 -1 0 0 0 0 0 1 2 0 0 20 0 1 0 3 4 5\n",
		 pid, ppid);
	put_text(root, path, line);
}

/*
 * A procfs holding one process, 100, beside entries the scan skips: 200 has
 * vanished, 300's stat is malformed, and self isn't a PID.
 */
static char *make_root(bool pid_max)
{
	char *root = t_tmpdir();

	put_process(root, 100, 1);
	put_dir(root, "200");
	put_dir(root, "300");
	put_text(root, "300/stat", "300 broken");
	put_dir(root, "self");
	put_text(root, "uptime", "123.45 99.0\n");
	if (pid_max) {
		put_dir(root, "sys");
		put_dir(root, "sys/kernel");
		put_text(root, "sys/kernel/pid_max", "4194304\n");
	}

	return root;
}

/* Append a getdents64 record for name at pos and return the next position. */
static size_t put_dirent(char *buf, size_t pos, const char *name)
{
	struct linux_dirent64 *record = (struct linux_dirent64 *)(buf + pos);
	size_t size =
		offsetof(struct linux_dirent64, d_name) + strlen(name) + 1;
	size_t reclen = (size + 7) / 8 * 8;

	memset(record, 0, reclen);
	record->d_reclen = (unsigned short)reclen;
	memcpy(record->d_name, name, strlen(name) + 1);

	return pos + reclen;
}

static void test_linux_parse_stat(void)
{
	proc_t proc = { 0 };

	T_OK(proc_linux_parse_stat(STAT_LINE("25"), 10000000, 4096, &proc));
	T_EQ(proc.pid, 0);
	T_EQ(proc.ppid, 7);
	T_STREQ(proc.comm, "a (b) c");
	T_EQ(proc.utime_ns, 3000000000ULL);
	T_EQ(proc.stime_ns, 2000000000ULL);
	T_EQ(proc.start_ns, 50000000000ULL);
	T_EQ(proc.rss_bytes, 102400);

	proc = (proc_t){ 0 };
	T_OK(proc_linux_parse_stat(STAT_LINE("-5"), 10000000, 4096, &proc));
	T_EQ(proc.rss_bytes, 0);
}

static void test_linux_parse_stat_rejects_malformed(void)
{
	proc_t proc = { 0 };

	T_ERR(proc_linux_parse_stat("42 no parens", 10000000, 4096, &proc),
	      EIO);
	T_ERR(proc_linux_parse_stat("42 (x) S 7", 10000000, 4096, &proc), EIO);
}

/* Linux kernel threads have names up to 63 characters. */
static void test_linux_parse_stat_long_name(void)
{
	const char *fields = strrchr(STAT_LINE("25"), ')') + 1;
	char name[71];
	char line[256];
	proc_t proc = { 0 };

	memset(name, 'k', 70);
	name[70] = '\0';

	snprintf(line, sizeof(line), "42 (%.63s)%s", name, fields);
	T_OK(proc_linux_parse_stat(line, 10000000, 4096, &proc));
	T_EQ(strlen(proc.comm), 63);

	proc = (proc_t){ 0 };
	snprintf(line, sizeof(line), "42 (%s)%s", name, fields);
	T_OK(proc_linux_parse_stat(line, 10000000, 4096, &proc));
	T_EQ(strlen(proc.comm), 63);
	T_MEMEQ(proc.comm, name, 63);
	T_EQ(proc.ppid, 7);
}

static void test_linux_next_dirent(void)
{
	char *buf = malloc(64);
	T_CHECK(buf != NULL);

	size_t len = put_dirent(buf, 0, "123");
	len = put_dirent(buf, len, "self");
	T_EQ(len, 48);

	size_t pos = 0;
	const char *name;
	T_OK(proc_linux_next_dirent(buf, len, &pos, &name));
	T_STREQ(name, "123");
	T_OK(proc_linux_next_dirent(buf, len, &pos, &name));
	T_STREQ(name, "self");
	T_ERR(proc_linux_next_dirent(buf, len, &pos, &name), ENOENT);
	free(buf);
}

static void test_linux_scan_skips_vanished_and_others(void)
{
	char *root = make_root(true);
	proc_backend_t *backend;
	proc_system_t sys;

	T_OK(proc_linux_open_at(root, &backend, &sys));
	T_EQ(sys.pid_min, 1);
	T_EQ(sys.pid_max, 4194304);
	T_EQ(sys.name_max, 15);

	proc_t proc = { 0 };
	T_OK(proc_scan_start(backend));
	T_OK(proc_scan_next(backend, &proc));
	T_EQ(proc.pid, 100);
	T_EQ(proc.ppid, 1);
	T_STREQ(proc.comm, "proc");
	proc = (proc_t){ 0 };
	T_ERR(proc_scan_next(backend, &proc), ENOENT);

	double uptime;
	T_OK(proc_uptime(backend, &uptime));
	T_NEAR(uptime, 123.45, 1e-9);

	proc_backend_close(backend);
	t_tmpdir_free(root);
}

static void test_linux_missing_pid_max(void)
{
	char *root = make_root(false);
	proc_backend_t *backend;
	proc_system_t sys;

	T_OK(proc_linux_open_at(root, &backend, &sys));
	T_EQ(sys.pid_max, INT32_MAX);

	proc_backend_close(backend);
	t_tmpdir_free(root);
}

static void test_linux_scan_crosses_dirent_buffer(void)
{
	enum { FIRST = 1000, COUNT = 3000 };
	char *root = t_tmpdir();
	for (int pid = FIRST; pid < FIRST + COUNT; pid++) {
		put_process(root, pid, 1);
	}

	proc_backend_t *backend;
	proc_system_t sys;
	T_OK(proc_linux_open_at(root, &backend, &sys));
	T_OK(proc_scan_start(backend));

	bool seen[COUNT] = { false };
	size_t found = 0;
	for (;;) {
		proc_t proc = { 0 };
		int rv = proc_scan_next(backend, &proc);
		if (rv == ENOENT) {
			break;
		}

		T_OK(rv);
		T_CHECK(proc.pid >= FIRST && proc.pid < FIRST + COUNT);
		T_CHECK(!seen[proc.pid - FIRST]);
		seen[proc.pid - FIRST] = true;
		found++;
	}
	T_EQ(found, COUNT);

	proc_backend_close(backend);
	t_tmpdir_free(root);
}

/* Scan every process and check that this one is there with its parent. */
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
			found = true;
		}
	}

	T_CHECK(found);
}

static void test_linux_rescan_finds_self(void)
{
	proc_backend_t *backend;
	proc_system_t sys;

	T_OK(proc_backend_open(&backend, &sys));
	scan_finds_self(backend);
	scan_finds_self(backend);
	proc_backend_close(backend);
}

static void test_linux_read_cmdline_appends(void)
{
	char *root = t_tmpdir();
	put_dir(root, "100");
	put_file(root, "100/cmdline", "a\0b c\0", 6);

	proc_backend_t *backend;
	proc_system_t sys;
	T_OK(proc_linux_open_at(root, &backend, &sys));

	buff_t out = { 0 };
	T_OK(buff_reserve(&out, 3));
	memcpy(out.data, "xy", 3);
	out.len = 2;

	T_OK(proc_read_cmdline(backend, 100, &out));
	T_EQ(out.len, 7);
	T_MEMEQ(out.data, "xya\0b c", 7);
	T_EQ(out.data[7], '\0');

	T_ERR(proc_read_cmdline(backend, 999, &out), ENOENT);
	T_EQ(out.len, 7);

	buff_free(&out);
	proc_backend_close(backend);
	t_tmpdir_free(root);
}

void backend_suite(void)
{
	T_RUN(test_linux_parse_stat);
	T_RUN(test_linux_parse_stat_rejects_malformed);
	T_RUN(test_linux_parse_stat_long_name);
	T_RUN(test_linux_next_dirent);
	T_RUN(test_linux_scan_skips_vanished_and_others);
	T_RUN(test_linux_missing_pid_max);
	T_RUN(test_linux_scan_crosses_dirent_buffer);
	T_RUN(test_linux_rescan_finds_self);
	T_RUN(test_linux_read_cmdline_appends);
}
