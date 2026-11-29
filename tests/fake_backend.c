#include <errno.h>
#include <string.h>

#include "fake_backend.h"

static proc_backend_t fake;
proc_backend_t *fake_backend = &fake;

static int fail(const proc_backend_t *backend, fake_call_t call)
{
	if (backend->failing != call) {
		return 0;
	}

	errno = EINTR;

	return backend->fail_code;
}

int proc_backend_open(proc_backend_t **out, proc_system_t *sys)
{
	int rv = fail(fake_backend, FAKE_OPEN);
	if (rv != 0) {
		return rv;
	}

	*sys = fake_backend->sys;
	*out = fake_backend;

	return 0;
}

void proc_backend_close(proc_backend_t *backend)
{
	(void)backend;
}

int proc_scan_start(proc_backend_t *backend)
{
	int rv = fail(backend, FAKE_SCAN_START);
	if (rv != 0) {
		return rv;
	}

	backend->next = 0;

	return 0;
}

int proc_scan_next(proc_backend_t *backend, proc_t *proc)
{
	if (backend->next == backend->fail_at) {
		int rv = fail(backend, FAKE_SCAN_NEXT);
		if (rv != 0) {
			return rv;
		}
	}

	if (backend->next == backend->n) {
		return ENOENT;
	}

	*proc = backend->procs[backend->next++].proc;

	return 0;
}

int proc_read_cmdline(proc_backend_t *backend, pid_t pid, buff_t *out)
{
	backend->cmdline_reads++;

	int rv = fail(backend, FAKE_READ_CMDLINE);
	if (rv != 0) {
		return rv;
	}

	for (size_t i = 0; i < backend->n; i++) {
		const fake_proc_t *entry = &backend->procs[i];
		if (entry->proc.pid != pid) {
			continue;
		}

		if (entry->cmdline_error) {
			return entry->cmdline_error;
		}

		rv = buff_reserve(out, out->len + entry->cmdline_len + 1);
		if (rv != 0) {
			return rv;
		}

		/* An entry left zeroed has an empty command line. */
		if (entry->cmdline_len) {
			memcpy(out->data + out->len, entry->cmdline,
			       entry->cmdline_len);
		}

		out->len += entry->cmdline_len;
		out->data[out->len] = '\0';

		return 0;
	}

	return ENOENT;
}

int proc_uptime(proc_backend_t *backend, double *seconds)
{
	int rv = fail(backend, FAKE_UPTIME);
	if (rv != 0) {
		return rv;
	}

	*seconds = backend->uptime;

	return 0;
}
