#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <regex.h>
#include <stdint.h>
#include <stdlib.h>

#include "collect.h"
#include "fake_backend.h"
#include "snapshot.h"
#include "suites.h"
#include "test.h"

#define LINUX_NAME_MAX 15
#define MACOS_NAME_MAX 16

/*
 * Pick the name in args (NULL-terminated, joined with NULs and no trailing
 * NUL, as the backends return them) and show the command line in text with
 * each NUL as '|' and the name in brackets.
 */
static const char *pick(size_t name_max, const char *comm,
			const char *const *args, buff_t **text)
{
	buff_t *cmdline = t_buff_new(MEM_UNTAGGED, 0);
	for (size_t i = 0; args[i]; i++) {
		size_t len = strlen(args[i]) + 1;
		T_OK(buff_reserve(&cmdline, cmdline->len + len));
		memcpy(cmdline->data + cmdline->len, args[i], len);
		cmdline->len += len;
	}

	if (cmdline->len > 0) {
		cmdline->len--;
	}

	span_t name =
		find_command_name(cmdline->data, cmdline->len, comm, name_max);
	T_OK(buff_reserve(text, cmdline->len + 3));
	buff_t *out = *text;
	out->len = 0;
	for (size_t i = 0; i <= cmdline->len; i++) {
		if (i == name.start) {
			out->data[out->len++] = '[';
		}

		if (i == name.end) {
			out->data[out->len++] = ']';
		}

		if (i < cmdline->len) {
			char c = cmdline->data[i];
			out->data[out->len++] = c ? c : '|';
		}
	}
	out->data[out->len] = '\0';
	buff_free(cmdline);

	return out->data;
}

#define ARGS(...) ((const char *const[]){ __VA_ARGS__, NULL })
#define NO_ARGS ((const char *const[]){ NULL })

static void test_collect_name_basename(void)
{
	buff_t *text = t_buff_new(MEM_UNTAGGED, 0);

	T_STREQ(pick(LINUX_NAME_MAX, "sleep", ARGS("sleep", "60"), &text),
		"[sleep]|60");
	T_STREQ(pick(LINUX_NAME_MAX, "sleep", ARGS("/usr/bin/sleep", "60"),
		     &text),
		"/usr/bin/[sleep]|60");
	T_STREQ(pick(LINUX_NAME_MAX, "my sleep",
		     ARGS("/path with spaces/my sleep", "60"), &text),
		"/path with spaces/[my sleep]|60");
	T_STREQ(pick(LINUX_NAME_MAX, "sleep", ARGS("./sleep"), &text),
		"./[sleep]");
	buff_free(text);
}

/* As after `bash ./script.sh`, or a #! script on macOS. */
static void test_collect_name_interpreter(void)
{
	buff_t *text = t_buff_new(MEM_UNTAGGED, 0);

	T_STREQ(pick(LINUX_NAME_MAX, "bash",
		     ARGS("/usr/bin/bash", "./some_other_script.sh"), &text),
		"/usr/bin/[bash]|./some_other_script.sh");
	T_STREQ(pick(LINUX_NAME_MAX, "sh", ARGS("/bin/sh", "/tmp/sh"), &text),
		"/bin/[sh]|/tmp/sh");
	buff_free(text);
}

/* Linux names a #! script's process after the script, not its interpreter. */
static void test_collect_name_script(void)
{
	buff_t *text = t_buff_new(MEM_UNTAGGED, 0);

	T_STREQ(pick(LINUX_NAME_MAX, "worker", ARGS("/bin/sh", "./worker"),
		     &text),
		"/bin/sh|./[worker]");
	T_STREQ(pick(LINUX_NAME_MAX, "some_other_scri",
		     ARGS("/usr/bin/bash", "./some_other_script.sh"), &text),
		"/usr/bin/bash|./[some_other_script.sh]");
	T_STREQ(pick(LINUX_NAME_MAX, "sleep",
		     ARGS("runner", "sleep", "/bin/sleep"), &text),
		"runner|[sleep]|/bin/sleep");
	buff_free(text);
}

static void test_collect_name_truncated(void)
{
	buff_t *text = t_buff_new(MEM_UNTAGGED, 0);
	const char *expected = "runner|60|/tests/[a-very-long-sleeper-name]";

	T_STREQ(pick(LINUX_NAME_MAX, "a-very-long-sle",
		     ARGS("runner", "60", "/tests/a-very-long-sleeper-name"),
		     &text),
		expected);
	T_STREQ(pick(MACOS_NAME_MAX, "a-very-long-slee",
		     ARGS("runner", "60", "/tests/a-very-long-sleeper-name"),
		     &text),
		expected);
	buff_free(text);
}

static void test_collect_name_whole_basename(void)
{
	buff_t *text = t_buff_new(MEM_UNTAGGED, 0);

	T_STREQ(pick(LINUX_NAME_MAX, "sleep", ARGS("runner", "sleeper"), &text),
		"[runner]|sleeper");
	T_STREQ(pick(LINUX_NAME_MAX, "sleep", ARGS("runner", "mysleep"), &text),
		"[runner]|mysleep");
	T_STREQ(pick(LINUX_NAME_MAX, "sleep", ARGS("runner", "/bin/sleep.sh"),
		     &text),
		"[runner]|/bin/sleep.sh");
	T_STREQ(pick(LINUX_NAME_MAX, "sleep", ARGS("runner", "sleep/"), &text),
		"[runner]|sleep/");
	buff_free(text);
}

static void test_collect_name_unmatched(void)
{
	buff_t *text = t_buff_new(MEM_UNTAGGED, 0);

	T_STREQ(pick(LINUX_NAME_MAX, "renamed",
		     ARGS("/usr/bin/python3", "server.py"), &text),
		"/usr/bin/[python3]|server.py");
	T_STREQ(pick(LINUX_NAME_MAX, "postgres", ARGS("postgres: checkpointer"),
		     &text),
		"[postgres: checkpointer]");
	T_STREQ(pick(LINUX_NAME_MAX, "", ARGS("/bin/sleep", "", "60"), &text),
		"/bin/[sleep]||60");
	buff_free(text);
}

static void test_collect_name_empty_arguments(void)
{
	buff_t *text = t_buff_new(MEM_UNTAGGED, 0);

	T_STREQ(pick(LINUX_NAME_MAX, "sleep", NO_ARGS, &text), "[]");
	T_STREQ(pick(LINUX_NAME_MAX, "sleep", ARGS(""), &text), "[]");
	T_STREQ(pick(LINUX_NAME_MAX, "sleep", ARGS("", "60"), &text), "[]|60");
	T_STREQ(pick(LINUX_NAME_MAX, "sleep", ARGS("", "sleep"), &text),
		"|[sleep]");
	buff_free(text);
}

#define PROC(p, pp) { .proc = { .pid = (p), .ppid = (pp), .comm = "process" } }

/* Serve n processes from procs, with an uptime of 1000. */
static void serve(fake_proc_t *procs, size_t n)
{
	*fake_backend = (proc_backend_t){
		.procs = procs,
		.n = n,
		.uptime = 1000,
	};
}

/* 10, with child 20, grandchild 30, and the unrelated 40. */
static void serve_family(fake_proc_t procs[4])
{
	const fake_proc_t family[] = {
		PROC(10, 1),
		PROC(20, 10),
		PROC(30, 20),
		PROC(40, 1),
	};

	memcpy(procs, family, sizeof(family));
	serve(procs, 4);
}

static void set_cmdline(fake_proc_t *entry, const char *cmdline, size_t len)
{
	entry->cmdline = cmdline;
	entry->cmdline_len = len;
	entry->cmdline_error = 0;
}

/*
 * Six processes under 10 in scan order 60, 20, 40, 10, 50, 30, with 60 and
 * 40 under 20: a long command line with an empty argument (10), "short"
 * (20), an empty one (30), an unreadable one (40), a control character (50)
 * and "before" (60).
 */
static void serve_commands(fake_proc_t procs[6])
{
	static char long_command[5005];
	static const char control[] = "line\nbreak";
	const fake_proc_t commands[] = {
		PROC(60, 20), PROC(20, 10), PROC(40, 20),
		PROC(10, 1),  PROC(50, 10), PROC(30, 10),
	};

	memset(long_command, 'x', 5000);
	memcpy(long_command + 5000, "\0tail", 5);
	memcpy(procs, commands, sizeof(commands));
	set_cmdline(&procs[0], "before", 6);
	set_cmdline(&procs[1], "short", 5);
	procs[2].cmdline_error = EACCES;
	set_cmdline(&procs[3], long_command, sizeof(long_command));
	set_cmdline(&procs[4], control, sizeof(control) - 1);
	set_cmdline(&procs[5], "", 0);
	serve(procs, 6);
}

static const proc_t *entry(const snapshot_t *snap, pid_t pid)
{
	uint32_t index = find_proc(snap, pid);
	T_NE(index, UINT32_MAX);

	return &snap->procs[index];
}

/* An initialized snapshot to collect into, as ptree makes for its frames. */
static snapshot_t fresh_snapshot(void)
{
	snapshot_t snap;
	T_OK(snapshot_init(&snap));

	return snap;
}

/* Collect the root's tree with command lines, name_max 15, as one frame, as a
 * ptree whose PID is 0, which no fixture uses. */
static int collect_tree(pid_t root, const regex_t *filter, snapshot_t *snap)
{
	const collect_query_t query = {
		.root = root,
		.filter = filter,
		.commands = 1,
		.name_max = LINUX_NAME_MAX,
	};

	return collect(fake_backend, &query, snap);
}

static void frame(pid_t root, snapshot_t *snap)
{
	T_OK(collect_tree(root, NULL, snap));
}

#define T_COMMAND(snap, pid, text, len)                                     \
	do {                                                                \
		const proc_t *t_p_ = entry(snap, pid);                      \
		T_EQ(t_p_->cmdline.end - t_p_->cmdline.start, len);         \
		T_MEMEQ((snap)->commands->data + t_p_->cmdline.start, text, \
			len);                                               \
	} while (0)

static void test_collect_root_and_descendants(void)
{
	fake_proc_t procs[4];
	snapshot_t snap = fresh_snapshot();

	serve_family(procs);
	T_OK(collect(fake_backend, &(collect_query_t){ .root = 10 }, &snap));
	T_EQ(snap.n, 4);
	T_EQ(snap.matched, 1);
	T_EQ(fake_backend->cmdline_reads, 0);
	T_EQ(entry(&snap, 10)->matched, 1);
	T_EQ(entry(&snap, 20)->matched, 0);
	T_EQ(entry(&snap, 10)->selected, 1);
	T_EQ(entry(&snap, 20)->selected, 1);
	T_EQ(entry(&snap, 30)->selected, 1);
	T_EQ(entry(&snap, 40)->selected, 0);
	T_NEAR(snap.uptime, 1000, 0);
	T_CHECK(snap.sampled_at.tv_sec != 0 || snap.sampled_at.tv_nsec != 0);
	snapshot_free(&snap);
}

static void test_collect_empty_scan(void)
{
	snapshot_t snap = fresh_snapshot();

	serve(NULL, 0);
	T_OK(collect(fake_backend, &(collect_query_t){ .root = 10 }, &snap));
	T_EQ(snap.n, 0);
	T_EQ(snap.matched, 0);
	snapshot_free(&snap);
}

static void test_collect_without_match_keeps_table(void)
{
	fake_proc_t procs[4];
	snapshot_t snap = fresh_snapshot();

	serve_family(procs);
	T_OK(collect(fake_backend, &(collect_query_t){ .root = 999 }, &snap));
	T_EQ(snap.n, 4);
	T_EQ(snap.matched, 0);
	for (size_t i = 0; i < snap.n; i++) {
		T_EQ(snap.procs[i].selected, 0);
	}

	snapshot_free(&snap);
}

static void compile(const char *pattern, regex_t *filter)
{
	T_EQ(regcomp(filter, pattern, REG_EXTENDED | REG_NOSUB), 0);
}

static void test_collect_filter_skips_self(void)
{
	fake_proc_t procs[] = {
		PROC(10, 1),
		PROC(20, 1),
	};
	snapshot_t snap = fresh_snapshot();
	regex_t filter;

	set_cmdline(&procs[0], "short", 5);
	set_cmdline(&procs[1], "short", 5);
	serve(procs, 2);
	compile("short", &filter);
	T_OK(collect(fake_backend,
		     &(collect_query_t){ .filter = &filter, .self = 10 },
		     &snap));
	T_EQ(fake_backend->cmdline_reads, 1);
	T_EQ(snap.matched, 1);
	T_EQ(entry(&snap, 20)->matched, 1);
	T_EQ(entry(&snap, 10)->matched, 0);
	regfree(&filter);
	snapshot_free(&snap);
}

static void test_collect_filter_ignores_unreadable_and_empty(void)
{
	fake_proc_t procs[6];
	snapshot_t snap = fresh_snapshot();
	regex_t filter;

	serve_commands(procs);
	compile("^short$", &filter);
	T_OK(collect(fake_backend, &(collect_query_t){ .filter = &filter },
		     &snap));
	T_EQ(snap.n, 6);
	T_EQ(snap.matched, 1);
	T_EQ(fake_backend->cmdline_reads, 6);
	T_EQ(entry(&snap, 20)->matched, 1);
	T_EQ(entry(&snap, 40)->matched, 0);
	T_EQ(entry(&snap, 30)->matched, 0);
	T_EQ(snap.commands->len, 0);
	regfree(&filter);
	snapshot_free(&snap);
}

/* A filter reads each command line once and keeps the selected ones. */
static void test_collect_filter_reads_each_command_once(void)
{
	fake_proc_t procs[6];
	snapshot_t snap = fresh_snapshot();
	regex_t filter;

	serve_commands(procs);
	compile("^short$", &filter);
	T_OK(collect_tree(0, &filter, &snap));
	T_EQ(fake_backend->cmdline_reads, 6);
	T_EQ(snap.matched, 1);
	T_COMMAND(&snap, 20, "short", 5);
	T_COMMAND(&snap, 60, "before", 6);
	T_COMMAND(&snap, 40, "", 0);
	T_COMMAND(&snap, 10, "", 0);
	T_COMMAND(&snap, 50, "", 0);
	T_COMMAND(&snap, 30, "", 0);
	T_EQ(snap.commands->len, sizeof("short") + sizeof("before"));
	regfree(&filter);
	snapshot_free(&snap);
}

/* ptree under a match shows its own command line, though it never matches. */
static void test_collect_filter_keeps_own_command_under_match(void)
{
	fake_proc_t procs[] = {
		PROC(20, 1),
		PROC(30, 20),
	};
	snapshot_t snap = fresh_snapshot();
	regex_t filter;
	const collect_query_t query = {
		.filter = &filter,
		.self = 30,
		.commands = 1,
		.name_max = LINUX_NAME_MAX,
	};

	set_cmdline(&procs[0], "short", 5);
	set_cmdline(&procs[1], "ptree\0short", 11);
	serve(procs, 2);
	compile("short", &filter);
	T_OK(collect(fake_backend, &query, &snap));
	T_EQ(fake_backend->cmdline_reads, 2);
	T_EQ(snap.matched, 1);
	T_EQ(entry(&snap, 30)->matched, 0);
	T_EQ(entry(&snap, 30)->selected, 1);
	T_COMMAND(&snap, 30, "ptree short", 11);
	regfree(&filter);
	snapshot_free(&snap);
}

/* A process under a match is still tested, so it can match too. */
static void test_collect_filter_marks_nested_match(void)
{
	fake_proc_t procs[6];
	snapshot_t snap = fresh_snapshot();
	regex_t filter;

	serve_commands(procs);
	compile("^short$| tail$", &filter);
	T_OK(collect_tree(0, &filter, &snap));
	T_EQ(fake_backend->cmdline_reads, 6);
	T_EQ(snap.matched, 2);
	T_EQ(entry(&snap, 10)->matched, 1);
	T_EQ(entry(&snap, 20)->matched, 1);
	regfree(&filter);
	snapshot_free(&snap);
}

/* Processes that are each other's parent, as PID reuse during a scan can
 * leave them, are still tested once each. */
static void test_collect_filter_tests_parent_cycle(void)
{
	fake_proc_t procs[] = {
		PROC(10, 20),
		PROC(20, 10),
		PROC(30, 1),
	};
	snapshot_t snap = fresh_snapshot();
	regex_t filter;

	set_cmdline(&procs[0], "short", 5);
	set_cmdline(&procs[1], "other", 5);
	set_cmdline(&procs[2], "short", 5);
	serve(procs, 3);
	compile("short", &filter);
	T_OK(collect_tree(0, &filter, &snap));
	T_EQ(fake_backend->cmdline_reads, 3);
	T_EQ(snap.matched, 2);
	T_EQ(entry(&snap, 10)->matched, 1);
	T_EQ(entry(&snap, 20)->matched, 0);
	T_EQ(entry(&snap, 30)->matched, 1);
	T_COMMAND(&snap, 30, "short", 5);
	regfree(&filter);
	snapshot_free(&snap);
}

/*
 * 10 and 20 each other's parent, as PID reuse during a scan can leave them,
 * with 30 below 10 and 40 below 30: "ten", "twenty", "root" and "child".
 */
static void serve_below_cycle(fake_proc_t procs[4])
{
	const fake_proc_t family[] = {
		PROC(10, 20),
		PROC(20, 10),
		PROC(30, 10),
		PROC(40, 30),
	};

	memcpy(procs, family, sizeof(family));
	set_cmdline(&procs[0], "ten", 3);
	set_cmdline(&procs[1], "twenty", 6);
	set_cmdline(&procs[2], "root", 4);
	set_cmdline(&procs[3], "child", 5);
	serve(procs, 4);
}

/* A root below a parent cycle has no parentless ancestor, yet the tree shows
 * it and its descendants. */
static void test_collect_commands_below_parent_cycle(void)
{
	fake_proc_t procs[4];
	snapshot_t snap = fresh_snapshot();

	serve_below_cycle(procs);
	T_OK(collect_tree(30, NULL, &snap));
	T_EQ(fake_backend->cmdline_reads, 2);
	T_COMMAND(&snap, 30, "root", 4);
	T_COMMAND(&snap, 40, "child", 5);
	snapshot_free(&snap);
}

static void test_collect_filter_below_parent_cycle(void)
{
	fake_proc_t procs[4];
	snapshot_t snap = fresh_snapshot();
	regex_t filter;

	serve_below_cycle(procs);
	compile("^root$", &filter);
	T_OK(collect_tree(0, &filter, &snap));
	T_EQ(fake_backend->cmdline_reads, 4);
	T_EQ(snap.matched, 1);
	T_EQ(entry(&snap, 30)->matched, 1);
	T_COMMAND(&snap, 30, "root", 4);
	T_COMMAND(&snap, 40, "child", 5);
	regfree(&filter);
	snapshot_free(&snap);
}

static void test_collect_reports_backend_errors(void)
{
	static const fake_call_t calls[] = {
		FAKE_SCAN_START,
		FAKE_SCAN_NEXT,
		FAKE_UPTIME,
	};
	fake_proc_t procs[4];
	snapshot_t snap = fresh_snapshot();
	regex_t filter;

	for (size_t i = 0; i < sizeof(calls) / sizeof(*calls); i++) {
		serve_family(procs);
		fake_backend->failing = calls[i];
		fake_backend->fail_code = EACCES;
		fake_backend->fail_at = 2;
		T_ERR(collect(fake_backend, &(collect_query_t){ .root = 10 },
			      &snap),
		      EACCES);
	}

	serve_family(procs);
	fake_backend->failing = FAKE_READ_CMDLINE;
	fake_backend->fail_code = ENOMEM;
	compile("x", &filter);
	T_ERR(collect(fake_backend, &(collect_query_t){ .filter = &filter },
		      &snap),
	      ENOMEM);
	regfree(&filter);
	snapshot_free(&snap);
}

static void test_collect_commands_selected_only(void)
{
	fake_proc_t procs[4];
	snapshot_t snap = fresh_snapshot();

	serve_family(procs);
	frame(10, &snap);
	T_EQ(fake_backend->cmdline_reads, 3);
	const proc_t *unselected = entry(&snap, 40);
	T_EQ(unselected->cmdline.start, unselected->cmdline.end);
	snapshot_free(&snap);
}

static void check_commands(const snapshot_t *snap, const char *last)
{
	static char long_text[5005];

	memset(long_text, 'x', 5000);
	memcpy(long_text + 5000, " tail", 5);
	T_COMMAND(snap, 10, long_text, sizeof(long_text));
	T_COMMAND(snap, 20, "short", 5);
	T_COMMAND(snap, 30, "", 0);
	T_COMMAND(snap, 40, "", 0);
	T_COMMAND(snap, 50, "line\nbreak", 10);
	T_COMMAND(snap, 60, last, strlen(last));
}

static void test_collect_commands_fresh_across_frames(void)
{
	fake_proc_t procs[6];
	snapshot_t snap = fresh_snapshot();

	serve_commands(procs);
	frame(10, &snap);
	T_EQ(snap.n, 6);
	check_commands(&snap, "before");

	set_cmdline(&procs[0], "after", 5);
	frame(10, &snap);
	T_EQ(snap.n, 6);
	check_commands(&snap, "after");
	snapshot_free(&snap);
}

static void test_collect_commands_highlight(void)
{
	fake_proc_t procs[6];
	snapshot_t snap = fresh_snapshot();

	serve_commands(procs);
	frame(10, &snap);
	T_EQ(entry(&snap, 20)->name.start, 0);
	T_EQ(entry(&snap, 20)->name.end, 5);
	T_EQ(entry(&snap, 10)->name.start, 0);
	T_EQ(entry(&snap, 10)->name.end, 5000);
	snapshot_free(&snap);
}

static void test_collect_commands_errors(void)
{
	fake_proc_t procs[6];
	snapshot_t snap = fresh_snapshot();

	serve_commands(procs);
	frame(10, &snap);
	T_COMMAND(&snap, 20, "short", 5);
	fake_backend->failing = FAKE_READ_CMDLINE;
	fake_backend->fail_code = ENOMEM;
	T_ERR(collect_tree(10, NULL, &snap), ENOMEM);

	fake_backend->fail_code = EACCES;
	T_OK(collect_tree(10, NULL, &snap));
	for (size_t i = 0; i < snap.n; i++) {
		T_EQ(snap.procs[i].cmdline.start, snap.procs[i].cmdline.end);
	}

	snapshot_free(&snap);
}

static void test_collect_reuse_drops_stale_processes(void)
{
	fake_proc_t procs[6];
	snapshot_t snap = fresh_snapshot();

	serve_commands(procs);
	frame(20, &snap);
	T_EQ(snap.n, 6);
	T_COMMAND(&snap, 20, "short", 5);
	T_COMMAND(&snap, 60, "before", 6);

	fake_backend->n = 3;
	procs[1].cmdline_error = EACCES;
	frame(20, &snap);
	T_EQ(snap.n, 3);
	T_EQ(find_proc(&snap, 10), UINT32_MAX);
	T_EQ(entry(&snap, 20)->selected, 1);
	T_COMMAND(&snap, 20, "", 0);
	T_COMMAND(&snap, 60, "before", 6);
	snapshot_free(&snap);
}

static void test_collect_keeps_other_snapshot_intact(void)
{
	fake_proc_t procs[6];
	fake_proc_t *many = calloc(300, sizeof(*many));
	proc_t *copy = calloc(300, sizeof(*copy));
	snapshot_t a = fresh_snapshot();
	snapshot_t b = fresh_snapshot();

	T_CHECK(many && copy);
	for (size_t i = 0; i < 300; i++) {
		many[i].proc.pid = (pid_t)(i + 1);
	}

	serve_commands(procs);
	T_OK(collect(fake_backend, &(collect_query_t){ .root = 10 }, &a));
	const proc_t *table = a.procs;

	serve(many, 300);
	T_OK(collect(fake_backend, &(collect_query_t){ .root = 1 }, &b));
	T_EQ(b.n, 300);
	const proc_t *other = b.procs;
	memcpy(copy, b.procs, 300 * sizeof(*copy));

	serve_commands(procs);
	T_OK(collect(fake_backend, &(collect_query_t){ .root = 10 }, &a));
	T_EQ(a.n, 6);
	T_CHECK(a.procs == table);
	T_EQ(b.n, 300);
	T_CHECK(b.procs == other);
	T_MEMEQ(b.procs, copy, 300 * sizeof(*copy));
	snapshot_free(&a);
	snapshot_free(&b);
	free(copy);
	free(many);
}

void collect_suite(void)
{
	T_RUN(test_collect_name_basename);
	T_RUN(test_collect_name_interpreter);
	T_RUN(test_collect_name_script);
	T_RUN(test_collect_name_truncated);
	T_RUN(test_collect_name_whole_basename);
	T_RUN(test_collect_name_unmatched);
	T_RUN(test_collect_name_empty_arguments);
	T_RUN(test_collect_root_and_descendants);
	T_RUN(test_collect_empty_scan);
	T_RUN(test_collect_without_match_keeps_table);
	T_RUN(test_collect_filter_skips_self);
	T_RUN(test_collect_filter_ignores_unreadable_and_empty);
	T_RUN(test_collect_filter_reads_each_command_once);
	T_RUN(test_collect_filter_keeps_own_command_under_match);
	T_RUN(test_collect_filter_marks_nested_match);
	T_RUN(test_collect_filter_tests_parent_cycle);
	T_RUN(test_collect_commands_below_parent_cycle);
	T_RUN(test_collect_filter_below_parent_cycle);
	T_RUN(test_collect_reports_backend_errors);
	T_RUN(test_collect_commands_selected_only);
	T_RUN(test_collect_commands_fresh_across_frames);
	T_RUN(test_collect_commands_highlight);
	T_RUN(test_collect_commands_errors);
	T_RUN(test_collect_reuse_drops_stale_processes);
	T_RUN(test_collect_keeps_other_snapshot_intact);
}
