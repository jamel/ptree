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

struct proc_scan {
	struct kinfo_proc *procs;
	size_t n;
	size_t next;
	uint64_t boot_ns;
	uint64_t tick_hz; /* CPU times count Mach ticks at this rate */
};

static uint64_t timeval_ns(struct timeval tv)
{
	return (uint64_t)tv.tv_sec * 1000000000 + (uint64_t)tv.tv_usec * 1000;
}

/* Returns 0, or -1 with errno set. */
static int boot_time_ns(uint64_t *ns)
{
	int mib[] = { CTL_KERN, KERN_BOOTTIME };
	struct timeval boot;
	size_t len = sizeof(boot);
	if (sysctl(mib, 2, &boot, &len, NULL, 0) != 0) {
		return -1;
	}

	*ns = timeval_ns(boot);

	return 0;
}

/*
 * Read the Mach tick rate. mach_timebase_info reports 1/1 to an x86_64 build
 * under Rosetta while libproc still counts native ticks, so ask the kernel.
 * Returns 0, or -1 with errno set.
 */
static int tick_hz(uint64_t *hz)
{
	int mib[] = { CTL_HW, HW_TB_FREQ };
	int value;
	size_t len = sizeof(value);
	if (sysctl(mib, 2, &value, &len, NULL, 0) != 0) {
		return -1;
	}

	if (value <= 0) {
		errno = EIO;
		return -1;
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
 * Returns NULL with errno set on failure.
 */
static struct kinfo_proc *read_procs(size_t *n)
{
	int mib[] = { CTL_KERN, KERN_PROC, KERN_PROC_ALL };
	struct kinfo_proc *procs = NULL;
	size_t len;

	do {
		if (sysctl(mib, 3, NULL, &len, NULL, 0) != 0) {
			break;
		}

		len += len / 8 + sizeof(*procs);
		procs = xrealloc(procs, len);
		if (sysctl(mib, 3, procs, &len, NULL, 0) == 0) {
			*n = len / sizeof(*procs);
			return procs;
		}
	} while (errno == ENOMEM);

	int error = errno;
	free(procs);
	errno = error;

	return NULL;
}

/*
 * Rewrite a KERN_PROCARGS2 buffer in place so that it starts with the
 * arguments, NUL-separated with no trailing NUL, and return their length, with
 * '\0' written there. The buffer holds argc, the executable path, NUL padding,
 * argc NUL-terminated arguments, then the environment, but it may end anywhere.
 * data has room for len + 1 bytes.
 */
static size_t procargs_args(char *data, size_t len)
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

proc_scan_t *proc_scan_open(void)
{
	uint64_t boot_ns;
	if (boot_time_ns(&boot_ns) != 0) {
		return NULL;
	}

	uint64_t hz;
	if (tick_hz(&hz) != 0) {
		return NULL;
	}

	size_t n;
	struct kinfo_proc *procs = read_procs(&n);
	if (!procs) {
		return NULL;
	}

	proc_scan_t *scan = xrealloc(NULL, sizeof(*scan));
	*scan = (proc_scan_t){
		.procs = procs,
		.n = n,
		.boot_ns = boot_ns,
		.tick_hz = hz,
	};

	return scan;
}

int proc_scan_next(proc_scan_t *scan, proc_t *proc, buff_t *buff)
{
	(void)buff;

	while (scan->next < scan->n) {
		const struct kinfo_proc *kp = &scan->procs[scan->next++];
		uint64_t start_ns = timeval_ns(kp->kp_proc.p_starttime);

		proc->pid = kp->kp_proc.p_pid;
		proc->ppid = kp->kp_eproc.e_ppid;
		proc->start_ns =
			start_ns > scan->boot_ns ? start_ns - scan->boot_ns : 0;
		snprintf(proc->comm, sizeof(proc->comm), "%.*s",
			 (int)sizeof(kp->kp_proc.p_comm), kp->kp_proc.p_comm);

		/* libproc can't read a zombie, but it stays in the tree. */
		if (kp->kp_proc.p_stat == SZOMB) {
			proc->usage_hidden = 1;
			return 1;
		}

		struct proc_taskinfo ti;
		int count = proc_pidinfo(proc->pid, PROC_PIDTASKINFO, 0, &ti,
					 sizeof(ti));
		if (count == (int)sizeof(ti)) {
			proc->utime_ns =
				ticks_ns(ti.pti_total_user, scan->tick_hz);
			proc->stime_ns =
				ticks_ns(ti.pti_total_system, scan->tick_hz);
			proc->rss_bytes = ti.pti_resident_size;
		} else if (count <= 0 && errno == ESRCH) {
			continue;
		} else {
			proc->usage_hidden = 1;
		}

		return 1;
	}

	return 0;
}

void proc_scan_close(proc_scan_t *scan)
{
	free(scan->procs);
	free(scan);
}

int proc_read_cmdline(pid_t pid, buff_t *buff)
{
	static size_t argmax;
	if (!argmax) {
		int mib[] = { CTL_KERN, KERN_ARGMAX };
		int value;
		size_t len = sizeof(value);
		if (sysctl(mib, 2, &value, &len, NULL, 0) != 0 || value <= 0) {
			return 0;
		}

		argmax = (size_t)value;
	}

	int mib[] = { CTL_KERN, KERN_PROCARGS2, pid };
	size_t len = argmax;
	buff_reserve(buff, argmax + 1);
	if (sysctl(mib, 3, buff->data, &len, NULL, 0) != 0) {
		return 0;
	}

	buff->len = procargs_args(buff->data, len);

	return 1;
}

int proc_uptime(double *seconds, buff_t *buff)
{
	(void)buff;

	uint64_t boot_ns;
	if (boot_time_ns(&boot_ns) != 0) {
		return -1;
	}

	struct timespec now;
	if (clock_gettime(CLOCK_REALTIME, &now) != 0) {
		return -1;
	}

	uint64_t now_ns =
		(uint64_t)now.tv_sec * 1000000000 + (uint64_t)now.tv_nsec;
	*seconds = now_ns > boot_ns ? (double)(now_ns - boot_ns) / 1e9 : 0;

	return 0;
}

int proc_read_system(proc_system_t *sys, buff_t *buff)
{
	(void)buff;

	long ncores = sysconf(_SC_NPROCESSORS_ONLN);
	if (ncores <= 0) {
		errno = EIO;
		return -1;
	}

	/* XNU's PID_MAX is 99999, and no sysctl exposes it. */
	*sys = (proc_system_t){
		.ncores = ncores,
		.pid_min = 0, /* kernel_task */
		.pid_max = 100000,
		.name_max = MAXCOMLEN,
	};

	return 0;
}
