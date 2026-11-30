#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700
/* macOS hides mkdtemp once _POSIX_C_SOURCE is defined. */
#define _DARWIN_C_SOURCE

#include <errno.h>
#include <ftw.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "test.h"

static const char *t_prog = "test";
static const char *t_filter;
static const char *t_current;
static bool t_matched;
static int t_ran;

void t_init(int argc, char **argv)
{
	if (argc > 0 && argv[0] != NULL) {
		t_prog = argv[0];
	}

	if (argc > 2) {
		fprintf(stderr, "usage: %s [test_name]\n", t_prog);
		exit(2);
	}

	t_filter = argc > 1 ? argv[1] : NULL;
	/* Keep the last progress line visible if a test aborts. */
	setvbuf(stdout, NULL, _IONBF, 0);
}

bool t_select(const char *name)
{
	if (t_filter != NULL && strcmp(t_filter, name) != 0) {
		return false;
	}

	t_matched = true;

	return true;
}

void t_begin(const char *name)
{
	t_current = name;
	printf("[ RUN  ] %s\n", name);
}

void t_end(const char *name)
{
	printf("[  OK  ] %s\n", name);
	t_current = NULL;
	t_ran++;
}

int t_done(void)
{
	if (t_filter != NULL && !t_matched) {
		fprintf(stderr, "%s: no test named '%s'\n", t_prog, t_filter);
		return 1;
	}

	printf("%d test(s) passed\n", t_ran);

	return 0;
}

static void t_where(const char *file, int line)
{
	fflush(stdout);
	fprintf(stderr, "%s:%d: ", file, line);
	if (t_current != NULL) {
		fprintf(stderr, "[%s] ", t_current);
	}
}

static _Noreturn void t_abort(void)
{
	fflush(stderr);
	abort();
}

void t_fail(const char *file, int line, const char *fmt, ...)
{
	va_list ap;

	t_where(file, line);
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
	t_abort();
}

void t_fail_eq(const char *file, int line, const char *op, const char *as,
	       const char *bs, uint64_t a, uint64_t b)
{
	t_where(file, line);
	fprintf(stderr,
		"%s(%s, %s) failed\n"
		"    left:  %" PRIu64 " (0x%" PRIx64 ", signed %" PRId64 ")\n"
		"    right: %" PRIu64 " (0x%" PRIx64 ", signed %" PRId64 ")\n",
		op, as, bs, a, a, (int64_t)a, b, b, (int64_t)b);
	t_abort();
}

void t_fail_err(const char *file, int line, const char *es, const char *cs,
		int got, int want)
{
	t_where(file, line);
	if (cs == NULL) {
		fprintf(stderr, "T_OK(%s) failed: %d (%s)\n", es, got,
			strerror(got));
	} else {
		fprintf(stderr,
			"T_ERR(%s, %s) failed: got %d (%s), want %d (%s)\n", es,
			cs, got, got == 0 ? "success" : strerror(got), want,
			strerror(want));
	}

	t_abort();
}

void t_fail_mem(const char *file, int line, const char *as, const char *bs,
		const void *a, const void *b, size_t n)
{
	const unsigned char *pa = a;
	const unsigned char *pb = b;
	size_t i = 0;
	size_t diffs = 0;

	while (i < n && pa[i] == pb[i]) {
		i++;
	}

	for (size_t j = i; j < n; j++) {
		diffs += pa[j] != pb[j];
	}

	t_where(file, line);
	fprintf(stderr,
		"T_MEMEQ(%s, %s, %zu) failed: first difference at offset %zu "
		"(0x%02x != 0x%02x), %zu byte(s) differ\n",
		as, bs, n, i, pa[i], pb[i], diffs);
	t_abort();
}

void t_fail_near(const char *file, int line, const char *as, const char *bs,
		 double a, double b, double tolerance)
{
	t_where(file, line);
	fprintf(stderr,
		"T_NEAR(%s, %s) failed\n"
		"    left:  %.17g\n"
		"    right: %.17g\n"
		"    tolerance: %g\n",
		as, bs, a, b, tolerance);
	t_abort();
}

char *t_tmpdir(void)
{
	const char *base = getenv("TMPDIR");
	if (base == NULL || *base == '\0') {
		base = "/tmp";
	}

	size_t len = strlen(base) + sizeof("/ptree-test.XXXXXX");
	char *path = malloc(len);
	if (path == NULL) {
		T_FAIL("t_tmpdir: out of memory");
	}

	snprintf(path, len, "%s/ptree-test.XXXXXX", base);
	if (mkdtemp(path) == NULL) {
		int rv = errno;
		T_FAIL("t_tmpdir: mkdtemp(%s): %s", path, strerror(rv));
	}

	return path;
}

static int t_rm_cb(const char *path, const struct stat *sb, int flag,
		   struct FTW *ftw)
{
	(void)sb;
	(void)flag;
	(void)ftw;
	if (remove(path) != 0) {
		int rv = errno;
		if (rv != ENOENT) {
			fprintf(stderr, "t_rmtree: remove(%s): %s\n", path,
				strerror(rv));
			return -1;
		}
	}

	return 0;
}

static void t_rmtree(const char *path)
{
	if (access(path, F_OK) != 0) {
		int rv = errno;
		if (rv == ENOENT) {
			return;
		}
	}

	if (nftw(path, t_rm_cb, 16, FTW_DEPTH | FTW_PHYS) != 0) {
		int rv = errno;
		T_FAIL("t_rmtree(%s) failed: %s", path, strerror(rv));
	}
}

void t_tmpdir_free(char *dir)
{
	t_rmtree(dir);
	free(dir);
}

buff_t *t_buff_new(mem_tag_t tag, size_t cap)
{
	buff_t *buff = buff_new(tag, cap);
	if (!buff) {
		T_FAIL("t_buff_new: out of memory");
	}

	return buff;
}
