#define _POSIX_C_SOURCE 200809L

#include "collect.h"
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
			const char *const *args, buff_t *text)
{
	buff_t cmdline = { 0 };
	for (size_t i = 0; args[i]; i++) {
		size_t len = strlen(args[i]) + 1;
		T_OK(buff_reserve(&cmdline, cmdline.len + len));
		memcpy(cmdline.data + cmdline.len, args[i], len);
		cmdline.len += len;
	}

	if (cmdline.len > 0) {
		cmdline.len--;
	}

	command_name_t name = find_command_name(&cmdline, comm, name_max);
	T_OK(buff_reserve(text, cmdline.len + 3));
	text->len = 0;
	for (size_t i = 0; i <= cmdline.len; i++) {
		if (i == name.start) {
			text->data[text->len++] = '[';
		}

		if (i == name.end) {
			text->data[text->len++] = ']';
		}

		if (i < cmdline.len) {
			char c = cmdline.data[i];
			text->data[text->len++] = c ? c : '|';
		}
	}
	text->data[text->len] = '\0';
	buff_free(&cmdline);

	return text->data;
}

#define ARGS(...) ((const char *const[]){ __VA_ARGS__, NULL })
#define NO_ARGS ((const char *const[]){ NULL })

static void test_collect_name_basename(void)
{
	buff_t text = { 0 };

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
	buff_free(&text);
}

/* As after `bash ./script.sh`, or a #! script on macOS. */
static void test_collect_name_interpreter(void)
{
	buff_t text = { 0 };

	T_STREQ(pick(LINUX_NAME_MAX, "bash",
		     ARGS("/usr/bin/bash", "./some_other_script.sh"), &text),
		"/usr/bin/[bash]|./some_other_script.sh");
	T_STREQ(pick(LINUX_NAME_MAX, "sh", ARGS("/bin/sh", "/tmp/sh"), &text),
		"/bin/[sh]|/tmp/sh");
	buff_free(&text);
}

/* Linux names a #! script's process after the script, not its interpreter. */
static void test_collect_name_script(void)
{
	buff_t text = { 0 };

	T_STREQ(pick(LINUX_NAME_MAX, "worker", ARGS("/bin/sh", "./worker"),
		     &text),
		"/bin/sh|./[worker]");
	T_STREQ(pick(LINUX_NAME_MAX, "some_other_scri",
		     ARGS("/usr/bin/bash", "./some_other_script.sh"), &text),
		"/usr/bin/bash|./[some_other_script.sh]");
	T_STREQ(pick(LINUX_NAME_MAX, "sleep",
		     ARGS("runner", "sleep", "/bin/sleep"), &text),
		"runner|[sleep]|/bin/sleep");
	buff_free(&text);
}

static void test_collect_name_truncated(void)
{
	buff_t text = { 0 };
	const char *expected = "runner|60|/tests/[a-very-long-sleeper-name]";

	T_STREQ(pick(LINUX_NAME_MAX, "a-very-long-sle",
		     ARGS("runner", "60", "/tests/a-very-long-sleeper-name"),
		     &text),
		expected);
	T_STREQ(pick(MACOS_NAME_MAX, "a-very-long-slee",
		     ARGS("runner", "60", "/tests/a-very-long-sleeper-name"),
		     &text),
		expected);
	buff_free(&text);
}

static void test_collect_name_whole_basename(void)
{
	buff_t text = { 0 };

	T_STREQ(pick(LINUX_NAME_MAX, "sleep", ARGS("runner", "sleeper"), &text),
		"[runner]|sleeper");
	T_STREQ(pick(LINUX_NAME_MAX, "sleep", ARGS("runner", "mysleep"), &text),
		"[runner]|mysleep");
	T_STREQ(pick(LINUX_NAME_MAX, "sleep", ARGS("runner", "/bin/sleep.sh"),
		     &text),
		"[runner]|/bin/sleep.sh");
	T_STREQ(pick(LINUX_NAME_MAX, "sleep", ARGS("runner", "sleep/"), &text),
		"[runner]|sleep/");
	buff_free(&text);
}

static void test_collect_name_unmatched(void)
{
	buff_t text = { 0 };

	T_STREQ(pick(LINUX_NAME_MAX, "renamed",
		     ARGS("/usr/bin/python3", "server.py"), &text),
		"/usr/bin/[python3]|server.py");
	T_STREQ(pick(LINUX_NAME_MAX, "postgres", ARGS("postgres: checkpointer"),
		     &text),
		"[postgres: checkpointer]");
	T_STREQ(pick(LINUX_NAME_MAX, "", ARGS("/bin/sleep", "", "60"), &text),
		"/bin/[sleep]||60");
	buff_free(&text);
}

static void test_collect_name_empty_arguments(void)
{
	buff_t text = { 0 };

	T_STREQ(pick(LINUX_NAME_MAX, "sleep", NO_ARGS, &text), "[]");
	T_STREQ(pick(LINUX_NAME_MAX, "sleep", ARGS(""), &text), "[]");
	T_STREQ(pick(LINUX_NAME_MAX, "sleep", ARGS("", "60"), &text), "[]|60");
	T_STREQ(pick(LINUX_NAME_MAX, "sleep", ARGS("", "sleep"), &text),
		"|[sleep]");
	buff_free(&text);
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
}
