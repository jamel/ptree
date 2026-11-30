/*
 * A backend for tests that serves a process table the test fills in. Link
 * tests/fake_backend.c in place of the real backend. It has no open or close:
 * tests fill fake_backend and pass it to the calls under test.
 */

#pragma once

#include <stddef.h>

#include "proc.h"

typedef enum {
	FAKE_NONE,
	FAKE_SCAN_START,
	FAKE_SCAN_NEXT,
	FAKE_READ_CMDLINE,
	FAKE_UPTIME,
} fake_call_t;

typedef struct {
	proc_t proc; /* what proc_scan_next copies out */
	const char *cmdline; /* cmdline_len bytes, NUL-separated */
	size_t cmdline_len;
	int cmdline_error; /* nonzero: proc_read_cmdline fails with it */
} fake_proc_t;

/*
 * The failing call sets errno to EINTR and returns fail_code, so a report
 * that read errno instead of the returned code would show. procs and n may
 * change between scans.
 */
struct proc_backend {
	fake_proc_t *procs;
	size_t n;
	size_t next;
	double uptime;
	fake_call_t failing;
	int fail_code;
	size_t fail_at; /* FAKE_SCAN_NEXT: fail on this call, from 0 */
	size_t cmdline_reads;
};

/* The one fake backend, which each test fills before its calls. */
extern proc_backend_t *fake_backend;
