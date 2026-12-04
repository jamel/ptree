#define _POSIX_C_SOURCE 200809L

#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "collect.h"
#include "fake_backend.h"
#include "mem.h"
#include "render.h"
#include "snapshot.h"
#include "suites.h"
#include "terminal.h"
#include "test.h"

/* PID width 7 and CPU width 5. */
static const proc_system_t sys = {
	.ncores = 8,
	.pid_min = 1,
	.pid_max = 4194304,
	.name_max = 15,
};

#define LINUX_NAME_MAX 15
#define MACOS_NAME_MAX 16

/* Pick the name in a joined command line and show it in brackets in text. */
static const char *pick(uint8_t name_max, const char *comm, const char *line,
			buff_t **text)
{
	size_t len = strlen(line);
	span_t name = find_command_name(line, len, comm, name_max);

	T_OK(buff_reserve(text, len + 3));
	buff_t *out = *text;
	out->len = 0;
	for (size_t i = 0; i <= len; i++) {
		if (i == name.start) {
			out->data[out->len++] = '[';
		}

		if (i == name.end) {
			out->data[out->len++] = ']';
		}

		if (i < len) {
			out->data[out->len++] = line[i];
		}
	}
	out->data[out->len] = '\0';

	return out->data;
}

static void test_render_name_basename(void)
{
	buff_t *text = t_buff_new(MEM_UNTAGGED, 0);

	T_STREQ(pick(LINUX_NAME_MAX, "sleep", "sleep 60", &text), "[sleep] 60");
	T_STREQ(pick(LINUX_NAME_MAX, "sleep", "/usr/bin/sleep 60", &text),
		"/usr/bin/[sleep] 60");
	T_STREQ(pick(LINUX_NAME_MAX, "my sleep",
		     "/path with spaces/my sleep 60", &text),
		"/path with spaces/[my sleep] 60");
	T_STREQ(pick(LINUX_NAME_MAX, "sleep", "./sleep", &text), "./[sleep]");
	buff_free(text);
}

/* As after `bash ./script.sh`, or a #! script on macOS. */
static void test_render_name_interpreter(void)
{
	buff_t *text = t_buff_new(MEM_UNTAGGED, 0);

	T_STREQ(pick(LINUX_NAME_MAX, "bash",
		     "/usr/bin/bash ./some_other_script.sh", &text),
		"/usr/bin/[bash] ./some_other_script.sh");
	T_STREQ(pick(LINUX_NAME_MAX, "sh", "/bin/sh /tmp/sh", &text),
		"/bin/[sh] /tmp/sh");
	buff_free(text);
}

/* Linux names a #! script's process after the script, not its interpreter. */
static void test_render_name_script(void)
{
	buff_t *text = t_buff_new(MEM_UNTAGGED, 0);

	T_STREQ(pick(LINUX_NAME_MAX, "worker", "/bin/sh ./worker", &text),
		"/bin/sh ./[worker]");
	T_STREQ(pick(LINUX_NAME_MAX, "some_other_scri",
		     "/usr/bin/bash ./some_other_script.sh", &text),
		"/usr/bin/bash ./[some_other_script.sh]");
	T_STREQ(pick(LINUX_NAME_MAX, "sleep", "runner sleep /bin/sleep", &text),
		"runner [sleep] /bin/sleep");
	buff_free(text);
}

static void test_render_name_truncated(void)
{
	buff_t *text = t_buff_new(MEM_UNTAGGED, 0);
	const char *line = "runner 60 /tests/a-very-long-sleeper-name";
	const char *expected = "runner 60 /tests/[a-very-long-sleeper-name]";

	T_STREQ(pick(LINUX_NAME_MAX, "a-very-long-sle", line, &text), expected);
	T_STREQ(pick(MACOS_NAME_MAX, "a-very-long-slee", line, &text),
		expected);
	T_STREQ(pick(LINUX_NAME_MAX, "a-very-long-sle",
		     "runner a-very-long-sleeper/x", &text),
		"[runner] a-very-long-sleeper/x");
	buff_free(text);
}

static void test_render_name_whole_basename(void)
{
	buff_t *text = t_buff_new(MEM_UNTAGGED, 0);

	T_STREQ(pick(LINUX_NAME_MAX, "sleep", "runner sleeper", &text),
		"[runner] sleeper");
	T_STREQ(pick(LINUX_NAME_MAX, "sleep", "runner mysleep", &text),
		"[runner] mysleep");
	T_STREQ(pick(LINUX_NAME_MAX, "sleep", "runner /bin/sleep.sh", &text),
		"[runner] /bin/sleep.sh");
	T_STREQ(pick(LINUX_NAME_MAX, "sleep", "runner sleep/", &text),
		"[runner] sleep/");
	buff_free(text);
}

/* Without comm, the first word's basename: a process may set its own. */
static void test_render_name_unmatched(void)
{
	buff_t *text = t_buff_new(MEM_UNTAGGED, 0);

	T_STREQ(pick(LINUX_NAME_MAX, "renamed", "/usr/bin/python3 server.py",
		     &text),
		"/usr/bin/[python3] server.py");
	T_STREQ(pick(LINUX_NAME_MAX, "postgres", "postgres: checkpointer",
		     &text),
		"[postgres:] checkpointer");
	T_STREQ(pick(LINUX_NAME_MAX, "sshd", "sshd: user@pts/0", &text),
		"[sshd:] user@pts/0");
	T_STREQ(pick(LINUX_NAME_MAX, "", "/bin/sleep  60", &text),
		"/bin/[sleep]  60");
	buff_free(text);
}

static void test_render_name_empty_arguments(void)
{
	buff_t *text = t_buff_new(MEM_UNTAGGED, 0);

	T_STREQ(pick(LINUX_NAME_MAX, "sleep", "", &text), "[]");
	T_STREQ(pick(LINUX_NAME_MAX, "sleep", " 60", &text), "[] 60");
	T_STREQ(pick(LINUX_NAME_MAX, "sleep", " sleep", &text), " [sleep]");
	buff_free(text);
}

static const char *size_text(uint64_t bytes, char *text, size_t size)
{
	format_size(text, size, bytes);

	return text;
}

static void test_render_view_widths(void)
{
	const proc_system_t small = { .ncores = 1, .pid_max = 10 };
	const proc_system_t large = { .ncores = 16, .pid_max = 100000 };
	view_t view;

	view_init(FORMAT_TREE, 0, &large, &view);
	T_EQ(view.pid_width, 5);
	T_EQ(view.cpu_width, 6);

	view_init(FORMAT_TREE, 0, &small, &view);
	T_EQ(view.pid_width, 3);
	T_EQ(view.cpu_width, 5);
}

static void test_render_sizes(void)
{
	static const struct {
		uint64_t bytes;
		const char *text;
	} cases[] = {
		{ 0, "0" },
		{ 1023, "1023" },
		{ 1024, "1.0K" },
		{ 10188, "9.9K" },
		{ 10189, "10K" },
		{ 10240, "10K" },
		{ 1048063, "1023K" },
		{ 1048064, "1.0M" },
		{ 1048576, "1.0M" },
		{ 1610612736, "1.5G" },
		{ 10737418240ULL, "10G" },
		{ 1099511627776ULL, "1.0T" },
		{ 1125899906842624ULL, "1024T" },
		{ 18446744073709551615ULL, "16777216T" },
	};
	char text[32];

	for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
		T_STREQ(size_text(cases[i].bytes, text, sizeof(text)),
			cases[i].text);
	}
}

static void test_render_usage_colors(void)
{
	T_STREQ(usage_color(0, 50, 90), "\033[32m");
	T_STREQ(usage_color(49.9, 50, 90), "\033[32m");
	T_STREQ(usage_color(50, 50, 90), "\033[33m");
	T_STREQ(usage_color(89.9, 50, 90), "\033[33m");
	T_STREQ(usage_color(90, 50, 90), "\033[31m");
	T_STREQ(usage_color(200, 50, 90), "\033[31m");
}

/* Make snap a snapshot over procs sampled at seconds on the sampling clock,
 * indexed by PID as cpu_usage reads a previous one. */
static void indexed(proc_t *procs, size_t n, time_t seconds, snapshot_t *snap)
{
	T_OK(snapshot_init(snap));
	snap->procs = procs;
	snap->n = n;
	snap->sampled_at = (struct timespec){ .tv_sec = seconds };
	T_OK(index_procs(snap));
}

static void test_render_cpu_usage(void)
{
	const proc_t proc = {
		.pid = 10,
		.start_ns = 900000000000ULL,
		.utime_ns = 10000000000ULL,
		.stime_ns = 1000000000ULL,
	};
	proc_t old = {
		.pid = 10,
		.start_ns = 900000000000ULL,
		.utime_ns = 9500000000ULL,
		.stime_ns = 1000000000ULL,
	};
	snapshot_t previous;

	indexed(&old, 1, 0, &previous);
	T_NEAR(cpu_usage(&proc, &previous, 1000, 1), 50.0, 1e-9);

	old.start_ns = 899000000000ULL;
	T_NEAR(cpu_usage(&proc, &previous, 1000, 1), 11.0, 1e-9);

	old.start_ns = proc.start_ns;
	old.usage_hidden = 1;
	T_NEAR(cpu_usage(&proc, &previous, 1000, 1), 11.0, 1e-9);

	old.usage_hidden = 0;
	old.utime_ns = 12000000000ULL;
	T_NEAR(cpu_usage(&proc, &previous, 1000, 1), 11.0, 1e-9);

	old.utime_ns = 9500000000ULL;
	T_NEAR(cpu_usage(&proc, &previous, 1000, 0), 11.0, 1e-9);

	old.pid = 20;
	T_OK(index_procs(&previous));
	T_NEAR(cpu_usage(&proc, &previous, 1000, 1), 11.0, 1e-9);

	T_NEAR(cpu_usage(&proc, &previous, 900, 0), 0.0, 1e-9);
	snapshot_free(&previous);
}

/* Each process started at 900 s and used 10 s, with 400K RSS. */
static void fill(proc_t *procs, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		procs[i].start_ns = 900000000000ULL;
		procs[i].utime_ns = 10000000000ULL;
		procs[i].rss_bytes = 409600;
		strcpy(procs[i].comm, "process");
	}
}

/* Sort, link and select a scanned table as collect does, at 1000 s since
 * boot and 10 s on the sampling clock. */
static void scan(proc_t *procs, size_t n, snapshot_t *snap)
{
	indexed(procs, n, 10, snap);
	snap->uptime = 1000;
	find_parents(snap);
	T_OK(link_children(snap, 0));
	select_procs(snap);
}

/* Render snap into a fresh, empty frame in place of *frame and return the
 * text, relinking for a list in scan order as collect does for one. */
static const char *print(format_t format, int color, snapshot_t *snap,
			 const snapshot_t *previous, buff_t **frame)
{
	view_t view;

	buff_free(*frame);
	*frame = t_buff_new(MEM_FRAME, 0);
	view_init(format, color, &sys, &view);
	if (format != FORMAT_TREE) {
		T_OK(link_children(snap, 1));
		select_procs(snap);
	}

	T_OK(render(&view, snap, previous, frame));
	T_CHECK((*frame)->len < (*frame)->cap);
	T_EQ(strlen((*frame)->data), (*frame)->len);

	return (*frame)->data;
}

/* Copy text without its SGR sequences into *out. */
static const char *strip_sgr(const char *text, buff_t **out)
{
	T_OK(buff_reserve(out, strlen(text) + 1));
	buff_t *plain = *out;
	plain->len = 0;
	while (*text) {
		if (text[0] == '\033' && text[1] == '[') {
			size_t length = 2 + strspn(text + 2, "0123456789;");
			if (text[length] == 'm') {
				text += length + 1;
				continue;
			}
		}

		plain->data[plain->len++] = *text++;
	}

	plain->data[plain->len] = '\0';

	return plain->data;
}

/*
 * Matched roots in a shuffled scan: 90 under the missing 900, 40 under its
 * unmatched parent 20, 10 above both 20 and 40, and 70 its own parent.
 */
static void overlapping(proc_t procs[7], snapshot_t *snap)
{
	const proc_t table[] = {
		{ .pid = 60, .ppid = 20 },
		{ .pid = 90, .ppid = 900, .matched = 1 },
		{ .pid = 40, .ppid = 20, .matched = 1 },
		{ .pid = 20, .ppid = 10 },
		{ .pid = 10, .matched = 1 },
		{ .pid = 50, .ppid = 40 },
		{ .pid = 70, .ppid = 70, .matched = 1 },
	};

	memcpy(procs, table, sizeof(table));
	fill(procs, 7);
	scan(procs, 7, snap);
}

static void test_render_lists_in_discovery_order(void)
{
	proc_t procs[7];
	snapshot_t snap;
	buff_t *frame = t_buff_new(MEM_FRAME, 0);

	overlapping(procs, &snap);
	T_STREQ(print(FORMAT_LINES, 0, &snap, NULL, &frame),
		"90\n40\n10\n70\n50\n20\n60\n");
	snapshot_free(&snap);

	overlapping(procs, &snap);
	T_STREQ(print(FORMAT_COMMA, 0, &snap, NULL, &frame),
		"90,40,10,70,50,20,60\n");
	snapshot_free(&snap);
	buff_free(frame);
}

static void test_render_tree_sorts_branches(void)
{
	proc_t procs[7];
	snapshot_t snap;
	buff_t *frame = t_buff_new(MEM_FRAME, 0);

	overlapping(procs, &snap);
	T_STREQ(print(FORMAT_TREE, 0, &snap, NULL, &frame),
		"    PID  %CPU   RSS COMMAND\n"
		"     10  10.0  400K [process]\n"
		"     20  10.0  400K  \\_ [process]\n"
		"     40  10.0  400K      \\_ [process]\n"
		"     50  10.0  400K      |   \\_ [process]\n"
		"     60  10.0  400K      \\_ [process]\n"
		"     70  10.0  400K [process]\n"
		"     90  10.0  400K [process]\n");
	snapshot_free(&snap);
	buff_free(frame);
}

/* Call render directly so switching formats doesn't rebuild selection. */
static void test_render_tree_preserves_list(void)
{
	const char *expected = "10\n40\n70\n90\n20\n50\n60\n";
	proc_t procs[7];
	snapshot_t snap;
	view_t view;
	buff_t *frame = t_buff_new(MEM_FRAME, 0);

	overlapping(procs, &snap);
	view_init(FORMAT_LINES, 0, &sys, &view);
	T_OK(render(&view, &snap, NULL, &frame));
	T_STREQ(frame->data, expected);

	view.format = FORMAT_TREE;
	frame->len = 0;
	T_OK(render(&view, &snap, NULL, &frame));

	view.format = FORMAT_LINES;
	frame->len = 0;
	T_OK(render(&view, &snap, NULL, &frame));
	T_STREQ(frame->data, expected);

	snapshot_free(&snap);
	buff_free(frame);
}

/* A PID the scan reported twice is listed twice, without looping. */
static void test_render_lists_repeated_pid(void)
{
	proc_t procs[] = {
		{ .pid = 20, .ppid = 10 },
		{ .pid = 10, .matched = 1 },
		{ .pid = 20, .ppid = 10 },
		{ .pid = 30, .ppid = 20 },
	};
	snapshot_t snap;
	buff_t *frame = t_buff_new(MEM_FRAME, 0);

	scan(procs, 4, &snap);
	T_STREQ(print(FORMAT_LINES, 0, &snap, NULL, &frame),
		"10\n20\n20\n30\n");
	snapshot_free(&snap);
	buff_free(frame);
}

static void test_render_roots_skip_unselected_siblings(void)
{
	proc_t procs[] = {
		{ .pid = 10 },
		{ .pid = 20, .ppid = 10, .matched = 1 },
		{ .pid = 30, .ppid = 10 },
		{ .pid = 40, .ppid = 10, .matched = 1 },
		{ .pid = 50, .ppid = 20 },
	};
	snapshot_t snap;
	buff_t *frame = t_buff_new(MEM_FRAME, 0);

	scan(procs, 5, &snap);
	T_STREQ(print(FORMAT_TREE, 0, &snap, NULL, &frame),
		"    PID  %CPU   RSS COMMAND\n"
		"     20   0.0     0 []\n"
		"     50   0.0     0  \\_ []\n"
		"     40   0.0     0 []\n");
	snapshot_free(&snap);
	buff_free(frame);
}

static void test_render_hidden_usage(void)
{
	proc_t procs[] = {
		{ .pid = 10, .matched = 1 },
		{ .pid = 20, .ppid = 10 },
	};
	snapshot_t snap;
	buff_t *frame = t_buff_new(MEM_FRAME, 0);

	fill(procs, 2);
	procs[1].usage_hidden = 1;
	scan(procs, 2, &snap);
	T_STREQ(print(FORMAT_TREE, 0, &snap, NULL, &frame),
		"    PID  %CPU   RSS COMMAND\n"
		"     10  10.0  400K [process]\n"
		"     20     -     -  \\_ [process]\n");
	T_CONTAINS(print(FORMAT_TREE, 1, &snap, NULL, &frame),
		   "\033[36m     20\033[0m     -     - ");
	snapshot_free(&snap);
	buff_free(frame);
}

/* Roots 10 to 60, where 40 also used 1 s of system time. */
static void flat(proc_t procs[6], snapshot_t *snap)
{
	for (size_t i = 0; i < 6; i++) {
		procs[i] = (proc_t){ .pid = (pid_t)(i + 1) * 10, .matched = 1 };
	}

	fill(procs, 6);
	procs[3].stime_ns = 1000000000ULL;
	scan(procs, 6, snap);
}

/* Check each row's %CPU in a plain tree of n rows. */
static void check_cpu(const char *text, const double *expected, size_t n)
{
	const char *row = strchr(text, '\n');

	for (size_t i = 0; i < n; i++) {
		double cpu;
		T_CHECK(row != NULL);
		T_EQ(sscanf(row + 1, "%*d %lf", &cpu), 1);
		T_NEAR(cpu, expected[i], 1e-9);
		row = strchr(row + 1, '\n');
	}

	T_CHECK(row != NULL && row[1] == '\0');
}

/*
 * The previous sample, 1 s before flat's: 10 used 1 s since, 20 restarted,
 * 30's user time and 40's system time went backwards, 50 was hidden, and 60
 * used 0.5 s.
 */
static void test_render_cpu_history(void)
{
	proc_t old[] = {
		{
			.pid = 10,
			.start_ns = 900000000000ULL,
			.utime_ns = 9000000000ULL,
		},
		{
			.pid = 20,
			.start_ns = 899990000000ULL,
			.utime_ns = 9000000000ULL,
		},
		{
			.pid = 30,
			.start_ns = 900000000000ULL,
			.utime_ns = 10010000000ULL,
		},
		{
			.pid = 40,
			.start_ns = 900000000000ULL,
			.utime_ns = 9000000000ULL,
			.stime_ns = 1010000000ULL,
		},
		{
			.pid = 50,
			.start_ns = 900000000000ULL,
			.utime_ns = 9000000000ULL,
			.usage_hidden = 1,
		},
		{
			.pid = 60,
			.start_ns = 900000000000ULL,
			.utime_ns = 9500000000ULL,
		},
	};
	static const double interval[] = { 100, 10, 10, 11, 10, 50 };
	static const double lifetime[] = { 10, 10, 10, 11, 10, 10 };
	snapshot_t previous;
	proc_t procs[6];
	snapshot_t snap;
	buff_t *frame = t_buff_new(MEM_FRAME, 0);

	indexed(old, 6, 9, &previous);
	flat(procs, &snap);
	check_cpu(print(FORMAT_TREE, 0, &snap, &previous, &frame), interval, 6);
	check_cpu(print(FORMAT_TREE, 0, &snap, NULL, &frame), lifetime, 6);

	previous.n = 0;
	check_cpu(print(FORMAT_TREE, 0, &snap, &previous, &frame), lifetime, 6);

	previous.n = 6;
	previous.sampled_at = snap.sampled_at;
	check_cpu(print(FORMAT_TREE, 0, &snap, &previous, &frame), lifetime, 6);
	snapshot_free(&previous);
	snapshot_free(&snap);
	buff_free(frame);
}

/* A frame without matches still keeps the whole table as the next previous. */
static void test_render_cpu_after_empty_frame(void)
{
	static const pid_t pids[] = { 60, 20, 40, 10, 50, 30 };
	static const double expected[] = { 900, 800, 700, 700, 500, 400 };
	fake_proc_t table[6];
	snapshot_t previous;
	proc_t procs[6];
	snapshot_t snap;
	buff_t *frame = t_buff_new(MEM_FRAME, 0);

	T_OK(snapshot_init(&previous));
	for (size_t i = 0; i < 6; i++) {
		table[i] = (fake_proc_t){
			.proc = {
				.pid = pids[i],
				.start_ns = 900000000000ULL,
				.utime_ns = (uint64_t)pids[i] * 100000000,
			},
		};
	}

	*fake_backend = (proc_backend_t){
		.procs = table,
		.n = 6,
		.uptime = 1000,
	};
	T_OK(collect(fake_backend, &(collect_query_t){ .root = 999 },
		     &previous));
	T_EQ(previous.matched, 0);
	previous.sampled_at = (struct timespec){ .tv_sec = 9 };

	flat(procs, &snap);
	check_cpu(print(FORMAT_TREE, 0, &snap, &previous, &frame), expected, 6);
	snapshot_free(&previous);
	snapshot_free(&snap);
	buff_free(frame);
}

/* Add a command line to snap as collect leaves it. */
static void set_command(snapshot_t *snap, pid_t pid, const char *text)
{
	proc_t *proc = &snap->procs[find_proc(snap, pid)];
	size_t len = strlen(text);

	proc->cmdline = (span_t){
		.start = snap->commands->len,
		.end = snap->commands->len + len,
	};
	T_OK(buff_reserve(&snap->commands, snap->commands->len + len + 1));
	memcpy(snap->commands->data + snap->commands->len, text, len + 1);
	snap->commands->len += len + 1;
}

/*
 * flat's roots with command lines: 5000 x's and " tail" (10), "short" (20),
 * none for 30 and 40, a newline (50), and "/bin/sh ./before" for a process
 * named before (60). The others are named process.
 */
static void commands(proc_t procs[6], char *xs, snapshot_t *snap)
{
	flat(procs, snap);
	memset(xs, 'x', 5000);
	strcpy(xs + 5000, " tail");
	set_command(snap, 10, xs);
	set_command(snap, 20, "short");
	set_command(snap, 50, "line\nbreak");
	set_command(snap, 60, "/bin/sh ./before");
	strcpy(snap->procs[find_proc(snap, 60)].comm, "before");
}

static void test_render_commands(void)
{
	static char xs[5006];
	static char expected[6000];
	proc_t procs[6];
	snapshot_t snap;
	buff_t *frame = t_buff_new(MEM_FRAME, 0);

	commands(procs, xs, &snap);
	snprintf(expected, sizeof(expected),
		 "    PID  %%CPU   RSS COMMAND\n"
		 "     10  10.0  400K %s\n"
		 "     20  10.0  400K short\n"
		 "     30  10.0  400K [process]\n"
		 "     40  11.0  400K [process]\n"
		 "     50  10.0  400K line?break\n"
		 "     60  10.0  400K /bin/sh ./before\n",
		 xs);
	T_STREQ(print(FORMAT_TREE, 0, &snap, NULL, &frame), expected);
	snapshot_free(&snap);
	buff_free(frame);
}

static void test_render_highlight(void)
{
	static char xs[5006];
	proc_t procs[6];
	snapshot_t snap;
	buff_t *plain = t_buff_new(MEM_FRAME, 0);
	buff_t *frame = t_buff_new(MEM_FRAME, 0);
	buff_t *stripped = t_buff_new(MEM_UNTAGGED, 0);

	commands(procs, xs, &snap);
	print(FORMAT_TREE, 0, &snap, NULL, &plain);
	const char *text = print(FORMAT_TREE, 1, &snap, NULL, &frame);
	T_CONTAINS(text, "\033[97mshort\033[0m");
	T_CONTAINS(text, "[\033[97mprocess\033[0m]");
	T_CONTAINS(text, "\033[97mxxxxx");
	T_CONTAINS(text, "\033[0m tail\n");
	T_CONTAINS(text, "\033[90m/bin/sh ./\033[97mbefore\033[0m\n");
	T_STREQ(strip_sgr(text, &stripped), plain->data);
	snapshot_free(&snap);
	buff_free(plain);
	buff_free(frame);
	buff_free(stripped);
}

static void test_render_control_characters(void)
{
	proc_t proc = { .pid = 10, .matched = 1 };
	snapshot_t snap;
	buff_t *frame = t_buff_new(MEM_FRAME, 0);

	fill(&proc, 1);
	scan(&proc, 1, &snap);
	set_command(&snap, 10, "a\tb\x7f");
	T_STREQ(print(FORMAT_TREE, 0, &snap, NULL, &frame),
		"    PID  %CPU   RSS COMMAND\n"
		"     10  10.0  400K a?b?\n");
	T_CONTAINS(print(FORMAT_TREE, 1, &snap, NULL, &frame),
		   "\033[97ma?b?\033[0m\n");
	snapshot_free(&snap);
	buff_free(frame);
}

/* CPU over a 100 s interval, with 800 as the maximum. */
static void test_render_usage_color_thresholds(void)
{
	static const struct {
		unsigned cpu;
		unsigned mib;
		int cpu_color;
		int mem_color;
		const char *rss;
	} cases[] = {
		{ 0, 0, 32, 32, "0" },
		{ 49, 99, 32, 32, "99M" },
		{ 50, 100, 33, 33, "100M" },
		{ 89, 1023, 33, 33, "1023M" },
		{ 90, 1024, 31, 31, "1.0G" },
		{ 200, 4096, 31, 31, "4.0G" },
		{ 0, 1024, 32, 31, "1.0G" },
		{ 90, 0, 31, 32, "0" },
		{ 100, 100, 31, 33, "100M" },
		{ 800, 1024 * 1024, 31, 31, "1.0T" },
	};
	buff_t *frame = t_buff_new(MEM_FRAME, 0);
	buff_t *stripped = t_buff_new(MEM_UNTAGGED, 0);

	for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
		proc_t old = { .pid = 10, .matched = 1, .start_ns = 1 };
		proc_t proc = old;
		proc.utime_ns = 1000000000ULL * cases[i].cpu;
		proc.rss_bytes = (uint64_t)cases[i].mib << 20;
		strcpy(proc.comm, "process");
		snapshot_t previous;
		indexed(&old, 1, 1, &previous);
		snapshot_t snap;
		scan(&proc, 1, &snap);
		snap.sampled_at.tv_sec = 101;

		char colored[64];
		char plain[128];
		snprintf(colored, sizeof(colored),
			 "\033[%dm%5.1f\033[0m \033[%dm%5s\033[0m",
			 cases[i].cpu_color, (double)cases[i].cpu,
			 cases[i].mem_color, cases[i].rss);
		snprintf(plain, sizeof(plain),
			 "    PID  %%CPU   RSS COMMAND\n"
			 "     10 %5.1f %5s [process]\n",
			 (double)cases[i].cpu, cases[i].rss);
		const char *text =
			print(FORMAT_TREE, 1, &snap, &previous, &frame);
		T_CONTAINS(text, colored);
		T_STREQ(strip_sgr(text, &stripped), plain);
		snapshot_free(&previous);
		snapshot_free(&snap);
	}

	buff_free(frame);
	buff_free(stripped);
}

static void test_render_reused_frame_has_no_stale_text(void)
{
	proc_t procs[7];
	proc_t one = { .pid = 10, .matched = 1 };
	snapshot_t tree;
	snapshot_t list;
	view_t view;
	buff_t *frame = t_buff_new(MEM_FRAME, 0);

	overlapping(procs, &tree);
	view_init(FORMAT_TREE, 0, &sys, &view);
	T_OK(render(&view, &tree, NULL, &frame));
	T_CHECK(frame->len > 3);

	frame->len = 0;
	scan(&one, 1, &list);
	view_init(FORMAT_LINES, 0, &sys, &view);
	T_OK(render(&view, &list, NULL, &frame));
	T_EQ(frame->len, 3);
	T_STREQ(frame->data, "10\n");
	snapshot_free(&tree);
	snapshot_free(&list);
	buff_free(frame);
}

static void test_redraw_restores_caller_locale(void)
{
	locale_t caller = newlocale(LC_CTYPE_MASK, "C", (locale_t)0);
	locale_t display = newlocale(LC_CTYPE_MASK, "C.UTF-8", (locale_t)0);
	char *text = NULL;
	size_t size = 0;

	T_CHECK(caller != (locale_t)0);
	T_CHECK(display != (locale_t)0);
	FILE *out = open_memstream(&text, &size);
	T_CHECK(out != NULL);

	locale_t original = uselocale(caller);
	redraw("é界é", 24, 80, 0, display, out);
	locale_t after = uselocale(original);
	T_CHECK(after == caller);
	T_EQ(fclose(out), 0);
	T_STREQ(text, SYNC_BEGIN "\033[Hé界é\033[J" SYNC_END);
	free(text);
	freelocale(display);
	freelocale(caller);
}

#define HOME "\033[H"
#define EL "\033[K"
#define ED "\033[J"

/* Redraw frame clipped to rows x cols, measuring characters in C.UTF-8,
 * check that it went out as one synchronized frame, and return what the
 * terminal got between SYNC_BEGIN and SYNC_END: the caller frees it. */
static char *draw(const char *frame, int rows, int cols, int color)
{
	locale_t display = newlocale(LC_CTYPE_MASK, "C.UTF-8", (locale_t)0);
	char *text = NULL;
	size_t size = 0;

	T_CHECK(display != (locale_t)0);
	FILE *out = open_memstream(&text, &size);
	T_CHECK(out != NULL);

	redraw(frame, rows, cols, color, display, out);
	T_EQ(fclose(out), 0);
	freelocale(display);

	size_t begin = strlen(SYNC_BEGIN), end = strlen(SYNC_END);
	T_CHECK(size >= begin + end);
	T_CHECK(memcmp(text, SYNC_BEGIN, begin) == 0);
	T_CHECK(strcmp(text + size - end, SYNC_END) == 0);
	text[size - end] = '\0';
	memmove(text, text + begin, size - end - begin + 1);

	return text;
}

#define T_DRAW(frame, rows, cols, color, expected)              \
	do {                                                    \
		char *t_text_ = draw(frame, rows, cols, color); \
		T_STREQ(t_text_, expected);                     \
		free(t_text_);                                  \
	} while (0)

static void test_redraw_clips_rows(void)
{
	char frame[61];
	char expected[sizeof(HOME) + 24 * sizeof("a" EL "\n")];

	for (size_t i = 0; i < 30; i++) {
		memcpy(frame + 2 * i, "a\n", 2);
	}

	frame[60] = '\0';
	strcpy(expected, HOME);
	for (size_t i = 0; i < 23; i++) {
		strcat(expected, "a" EL "\n");
	}

	strcat(expected, "a" EL);
	T_DRAW(frame, 24, 80, 0, expected);
}

/* A wrapped row counts against the rows, and a full row's own newline
 * doesn't add a blank one. */
static void test_redraw_wraps_columns(void)
{
	T_DRAW("abcdef", 24, 4, 0, HOME "abcd\nef" ED);
	T_DRAW("abcdefghi", 2, 4, 0, HOME "abcd\nefgh");
	T_DRAW("abcd\nef", 24, 4, 0, HOME "abcd\nef" ED);
}

static void test_redraw_wide_characters(void)
{
	T_DRAW("abc界", 24, 4, 0, HOME "abc" EL "\n界" ED);
	T_DRAW("界", 24, 1, 0, HOME "?\n" ED);
}

/* An invalid byte shows as one column of '?'. */
static void test_redraw_invalid_bytes(void)
{
	T_DRAW("a\377b", 24, 80, 0, HOME "a?b" ED);
	T_DRAW("\377abcd", 24, 4, 0, HOME "?abc\nd" ED);
}

static void test_redraw_sgr_takes_no_columns(void)
{
	T_DRAW("\033[97mabcd\033[0m", 24, 4, 0,
	       HOME "\033[97mabcd\033[0m\n" ED);
}

/* Clipping drops the reset at the end of a styled field. */
static void test_redraw_resets_color_when_clipped(void)
{
	const char *frame = "\033[97ma\nb\nc\033[0m\n";

	T_DRAW(frame, 2, 80, 1, HOME "\033[97ma" EL "\nb" EL "\033[0m");
	T_DRAW(frame, 2, 80, 0, HOME "\033[97ma" EL "\nb" EL);
}

/* A refresh overwrites the last frame instead of clearing the screen first,
 * so a terminal that paints mid-refresh never shows blank rows. Only what the
 * frame leaves uncovered is erased: the rest of each short row and the rows
 * below. A full row is left alone, because erasing with the cursor parked on
 * its last column would remove that column's character. */
static void test_redraw_overwrites_in_place(void)
{
	T_DRAW("", 3, 4, 0, HOME ED);
	T_DRAW("ab\nc\n", 3, 4, 0, HOME "ab" EL "\nc" EL "\n" ED);
	T_DRAW("ab\nc\nd\n", 3, 4, 0, HOME "ab" EL "\nc" EL "\nd" EL);
	T_DRAW("abcd\n", 3, 4, 0, HOME "abcd\n" ED);
	T_DRAW("ab\nabcd", 3, 4, 0, HOME "ab" EL "\nabcd\n" ED);
	T_DRAW("a\nb\nabcd", 3, 4, 0, HOME "a" EL "\nb" EL "\nabcd");
}

void render_suite(void)
{
	T_RUN(test_render_name_basename);
	T_RUN(test_render_name_interpreter);
	T_RUN(test_render_name_script);
	T_RUN(test_render_name_truncated);
	T_RUN(test_render_name_whole_basename);
	T_RUN(test_render_name_unmatched);
	T_RUN(test_render_name_empty_arguments);
	T_RUN(test_render_view_widths);
	T_RUN(test_render_sizes);
	T_RUN(test_render_usage_colors);
	T_RUN(test_render_cpu_usage);
	T_RUN(test_render_lists_in_discovery_order);
	T_RUN(test_render_tree_sorts_branches);
	T_RUN(test_render_tree_preserves_list);
	T_RUN(test_render_lists_repeated_pid);
	T_RUN(test_render_roots_skip_unselected_siblings);
	T_RUN(test_render_hidden_usage);
	T_RUN(test_render_cpu_history);
	T_RUN(test_render_cpu_after_empty_frame);
	T_RUN(test_render_commands);
	T_RUN(test_render_highlight);
	T_RUN(test_render_control_characters);
	T_RUN(test_render_usage_color_thresholds);
	T_RUN(test_render_reused_frame_has_no_stale_text);
	T_RUN(test_redraw_restores_caller_locale);
	T_RUN(test_redraw_clips_rows);
	T_RUN(test_redraw_wraps_columns);
	T_RUN(test_redraw_wide_characters);
	T_RUN(test_redraw_invalid_bytes);
	T_RUN(test_redraw_sgr_takes_no_columns);
	T_RUN(test_redraw_resets_color_when_clipped);
	T_RUN(test_redraw_overwrites_in_place);
}
