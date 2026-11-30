#define _POSIX_C_SOURCE 200809L

#include "opts.h"
#include "suites.h"
#include "test.h"

#define ARGV(...) ((char *[]){ "ptree", __VA_ARGS__, NULL })

static void parse(char **argv, cli_opts_t *opts)
{
	int argc = 0;
	while (argv[argc]) {
		argc++;
	}

	T_EQ(parse_opts(argc, argv, opts), PARSE_OK);
}

static void test_opts_pid(void)
{
	cli_opts_t opts;

	parse(ARGV("-p", "42"), &opts);
	T_EQ(opts.root, 42);
	T_STREQ(opts.root_arg, "42");
	T_EQ(opts.format, FORMAT_TREE);
	T_EQ(opts.watch, 0);
	T_EQ(opts.stats, 0);
	T_EQ(opts.interval.tv_sec, 5);
	T_EQ(opts.interval.tv_nsec, 0);
	T_EQ(opts.use_filter, 0);
}

static void test_opts_list_and_comma(void)
{
	cli_opts_t opts;

	parse(ARGV("-l", "-p", "1"), &opts);
	T_EQ(opts.format, FORMAT_LINES);

	parse(ARGV("-c", "-l", "-p", "1"), &opts);
	T_EQ(opts.format, FORMAT_COMMA);

	parse(ARGV("-l", "-c", "-p", "1"), &opts);
	T_EQ(opts.format, FORMAT_COMMA);
}

static void test_opts_watch_forms(void)
{
	cli_opts_t opts;

	parse(ARGV("--watch", "-p", "1"), &opts);
	T_EQ(opts.watch, 1);
	T_EQ(opts.interval.tv_sec, 5);
	T_EQ(opts.interval.tv_nsec, 0);

	parse(ARGV("--watch=0.5", "-p", "1"), &opts);
	T_EQ(opts.watch, 1);
	T_EQ(opts.interval.tv_sec, 0);
	T_EQ(opts.interval.tv_nsec, 500000000);

	parse(ARGV("--watch", "2", "-p", "1"), &opts);
	T_EQ(opts.watch, 1);
	T_EQ(opts.interval.tv_sec, 2);
	T_EQ(opts.interval.tv_nsec, 0);
}

static void test_opts_filter(void)
{
	cli_opts_t opts;

	parse(ARGV("-f", "^a+$"), &opts);
	T_EQ(opts.use_filter, 1);
	T_EQ(regexec(&opts.filter, "aaa", 0, NULL, 0), 0);
	T_EQ(regexec(&opts.filter, "ab", 0, NULL, 0), REG_NOMATCH);
	regfree(&opts.filter);
}

static void test_opts_parse_twice(void)
{
	cli_opts_t first;
	cli_opts_t second;

	parse(ARGV("-c", "-p", "7"), &first);
	parse(ARGV("-c", "-p", "7"), &second);
	T_EQ(first.format, FORMAT_COMMA);
	T_EQ(first.root, 7);
	T_STREQ(first.root_arg, "7");
	T_EQ(second.format, first.format);
	T_EQ(second.root, first.root);
	T_STREQ(second.root_arg, first.root_arg);
}

static void test_opts_stats(void)
{
	cli_opts_t opts;

	parse(ARGV("--stats", "--watch", "-p", "42"), &opts);
	T_EQ(opts.stats, 1);
	T_EQ(opts.watch, 1);
	T_EQ(opts.root, 42);
	parse(ARGV("-p", "42"), &opts);
	T_EQ(opts.stats, 0);
}

void opts_suite(void)
{
	T_RUN(test_opts_pid);
	T_RUN(test_opts_list_and_comma);
	T_RUN(test_opts_watch_forms);
	T_RUN(test_opts_filter);
	T_RUN(test_opts_parse_twice);
	T_RUN(test_opts_stats);
}
