/*
 * The macOS backend: processes come from sysctl, and CPU and memory usage from
 * libproc. Without root, processes owned by other users have no usage and no
 * command line.
 */

#include <errno.h>
#include <libproc.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/param.h>
#include <sys/proc.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "proc.h"
#include "proc_macos.h"

struct proc_backend {
	buff_t *procs; /* the kinfo_proc array of the current scan */
	size_t n;
	size_t next;
	uint64_t boot_ns;
	uint64_t tick_hz; /* CPU times count Mach ticks at this rate */
	size_t argmax; /* 0 until a command line read reads it */
};

static uint64_t timeval_ns(struct timeval tv)
{
	return (uint64_t)tv.tv_sec * 1000000000 + (uint64_t)tv.tv_usec * 1000;
}

static int boot_time_ns(uint64_t *ns)
{
	int mib[] = { CTL_KERN, KERN_BOOTTIME };
	struct timeval boot;
	size_t len = sizeof(boot);
	if (sysctl(mib, 2, &boot, &len, NULL, 0) != 0) {
		return errno;
	}

	*ns = timeval_ns(boot);

	return 0;
}

/*
 * Read the Mach tick rate. mach_timebase_info reports 1/1 to an x86_64 build
 * under Rosetta while libproc still counts native ticks, so ask the kernel.
 */
static int tick_hz(uint64_t *hz)
{
	int mib[] = { CTL_HW, HW_TB_FREQ };
	int value;
	size_t len = sizeof(value);
	if (sysctl(mib, 2, &value, &len, NULL, 0) != 0) {
		return errno;
	}

	if (value <= 0) {
		return EIO;
	}

	*hz = (uint64_t)value;

	return 0;
}

/* Split the conversion so that ticks * 1e9 can't overflow. */
static uint64_t ticks_ns(uint64_t ticks, uint64_t hz)
{
	return ticks / hz * 1000000000 + ticks % hz * 1000000000 / hz;
}

/*
 * Read the whole process table. It can grow between the size query and the
 * read, so allocate some slack, and start over if it outgrew that too.
 */
static int read_procs(buff_t **table, size_t *n)
{
	int mib[] = { CTL_KERN, KERN_PROC, KERN_PROC_ALL };

	for (;;) {
		size_t len;
		if (sysctl(mib, 3, NULL, &len, NULL, 0) != 0) {
			return errno;
		}

		/* An ENOMEM here is real, unlike sysctl's "buffer too small". */
		int rv = buff_reserve(table, len + len / 8 +
						     sizeof(struct kinfo_proc));
		if (rv != 0) {
			return rv;
		}

		len = (*table)->cap;
		if (sysctl(mib, 3, (*table)->data, &len, NULL, 0) == 0) {
			*n = len / sizeof(struct kinfo_proc);
			return 0;
		}

		rv = errno;
		if (rv != ENOMEM) {
			return rv;
		}
	}
}

size_t procargs_args(char *data, size_t len)
{
	const char *end = data + len;
	const char *args = NULL;
	int argc = 0;

	if (len >= sizeof(argc)) {
		memcpy(&argc, data, sizeof(argc));
		args = memchr(data + sizeof(argc), '\0', len - sizeof(argc));
	}

	size_t n = 0;
	if (args) {
		while (args < end && *args == '\0') {
			args++;
		}

		const char *next = args;
		for (int i = 0; i < argc; i++) {
			const char *nul =
				memchr(next, '\0', (size_t)(end - next));
			if (!nul) {
				break;
			}

			next = nul + 1;
		}

		n = next > args ? (size_t)(next - args) - 1 : 0;
		memmove(data, args, n);
	}

	data[n] = '\0';

	return n;
}

int proc_backend_open(proc_backend_t **out, proc_system_t *sys)
{
	long ncores = sysconf(_SC_NPROCESSORS_ONLN);
	if (ncores <= 0) {
		return EIO;
	}

	uint64_t hz;
	int rv = tick_hz(&hz);
	if (rv != 0) {
		return rv;
	}

	proc_backend_t *backend = calloc(1, sizeof(*backend));
	if (!backend) {
		return ENOMEM;
	}

	backend->procs = buff_new(MEM_BACKEND_PROCS, BUFF_DEFAULT_CAP);
	if (!backend->procs) {
		free(backend);
		return ENOMEM;
	}

	backend->tick_hz = hz;
	/* XNU's PID_MAX is 99999, and no sysctl exposes it. */
	*sys = (proc_system_t){
		.ncores = ncores,
		.pid_min = 0, /* kernel_task */
		.pid_max = 100000,
		.name_max = MAXCOMLEN,
	};
	*out = backend;

	return 0;
}

void proc_backend_close(proc_backend_t *backend)
{
	buff_free(backend->procs);
	free(backend);
}

int proc_scan_start(proc_backend_t *backend)
{
	backend->n = 0;
	backend->next = 0;

	int rv = boot_time_ns(&backend->boot_ns);
	if (rv != 0) {
		return rv;
	}

	return read_procs(&backend->procs, &backend->n);
}

int proc_scan_next(proc_backend_t *backend, proc_t *proc)
{
	const struct kinfo_proc *procs =
		(const struct kinfo_proc *)backend->procs->data;

	while (backend->next < backend->n) {
		const struct kinfo_proc *kp = &procs[backend->next++];
		uint64_t start_ns = timeval_ns(kp->kp_proc.p_starttime);

		proc->pid = kp->kp_proc.p_pid;
		proc->ppid = kp->kp_eproc.e_ppid;
		proc->start_ns = start_ns > backend->boot_ns ?
					 start_ns - backend->boot_ns :
					 0;
		snprintf(proc->comm, sizeof(proc->comm), "%.*s",
			 (int)sizeof(kp->kp_proc.p_comm), kp->kp_proc.p_comm);

		/* libproc can't read a zombie, but it stays in the tree. */
		if (kp->kp_proc.p_stat == SZOMB) {
			proc->usage_hidden = 1;
			return 0;
		}

		struct proc_taskinfo ti;
		int count = proc_pidinfo(proc->pid, PROC_PIDTASKINFO, 0, &ti,
					 sizeof(ti));
		if (count == (int)sizeof(ti)) {
			proc->utime_ns =
				ticks_ns(ti.pti_total_user, backend->tick_hz);
			proc->stime_ns =
				ticks_ns(ti.pti_total_system, backend->tick_hz);
			proc->rss_bytes = ti.pti_resident_size;
		} else if (count <= 0 && errno == ESRCH) {
			continue;
		} else {
			proc->usage_hidden = 1;
		}

		return 0;
	}

	return ENOENT;
}

static int read_argmax(size_t *argmax)
{
	int mib[] = { CTL_KERN, KERN_ARGMAX };
	int value;
	size_t len = sizeof(value);
	if (sysctl(mib, 2, &value, &len, NULL, 0) != 0) {
		return errno;
	}

	if (value <= 0) {
		return EIO;
	}

	*argmax = (size_t)value;

	return 0;
}

/* A failed KERN_ARGMAX read costs only command lines, and is retried. */
int proc_read_cmdline(proc_backend_t *backend, pid_t pid, buff_t **out)
{
	if (!backend->argmax) {
		int rv = read_argmax(&backend->argmax);
		if (rv != 0) {
			return rv;
		}
	}

	int rv = buff_reserve(out, (*out)->len + backend->argmax + 1);
	if (rv != 0) {
		return rv;
	}

	buff_t *buff = *out;
	int mib[] = { CTL_KERN, KERN_PROCARGS2, pid };
	char *data = buff->data + buff->len;
	size_t len = backend->argmax;
	if (sysctl(mib, 3, data, &len, NULL, 0) != 0) {
		return errno;
	}

	buff->len += procargs_args(data, len);

	return 0;
}

int proc_uptime(proc_backend_t *backend, double *seconds)
{
	(void)backend;

	uint64_t boot_ns;
	int rv = boot_time_ns(&boot_ns);
	if (rv != 0) {
		return rv;
	}

	struct timespec now;
	if (clock_gettime(CLOCK_REALTIME, &now) != 0) {
		return errno;
	}

	uint64_t now_ns =
		(uint64_t)now.tv_sec * 1000000000 + (uint64_t)now.tv_nsec;
	*seconds = now_ns > boot_ns ? (double)(now_ns - boot_ns) / 1e9 : 0;

	return 0;
}
