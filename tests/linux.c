/*
 * Run proc_linux.c's process scan over a faulty readdir, so test_linux.py can
 * check how the scan ends. argv[1] names the case.
 */

#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700

#include <dirent.h>

static struct dirent *fixture_readdir(DIR *dir);

#define readdir fixture_readdir
#include "proc_linux.c"
#undef readdir

static const char *fixture_case;
static int fixture_calls;

/* Only the first call is faulty: later ones read the real /proc. */
static struct dirent *fixture_readdir(DIR *dir)
{
	static struct dirent made_up;
	if (fixture_calls++ != 0) {
		return readdir(dir);
	}

	if (strcmp(fixture_case, "readdir-error") == 0) {
		errno = EIO;
		return NULL;
	}

	strcpy(made_up.d_name, "999999999"); /* above any pid_max */

	return &made_up;
}

int main(int argc, char **argv)
{
	if (argc != 2) {
		return 2;
	}

	if (strcmp(argv[1], "vanished") != 0 &&
	    strcmp(argv[1], "readdir-error") != 0) {
		return 2;
	}

	fixture_case = argv[1];
	proc_scan_t *scan;
	int rv = proc_scan_open(&scan);
	if (rv != 0) {
		fprintf(stderr, "proc_scan_open: %s\n", strerror(rv));
		return 1;
	}

	buff_t buff = { 0 };
	pid_t self = getpid();
	int found = 0;
	for (;;) {
		proc_t proc = { 0 };
		rv = proc_scan_next(scan, &proc, &buff);
		if (rv != 0) {
			break;
		}

		found |= proc.pid == self;
	}
	proc_scan_close(scan);
	buff_free(&buff);

	printf("found self: %s, ended: %s\n", found ? "yes" : "no",
	       rv == ENOENT ? "end" : strerror(rv));

	return 0;
}
