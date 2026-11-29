#define _POSIX_C_SOURCE 200809L

#include "render.h"
#include "suites.h"
#include "test.h"

static const char *size_text(uint64_t bytes, char *text, size_t size)
{
	format_size(text, size, bytes);

	return text;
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
	const snapshot_t previous = { .procs = &old, .n = 1 };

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
	T_NEAR(cpu_usage(&proc, &previous, 1000, 1), 11.0, 1e-9);

	T_NEAR(cpu_usage(&proc, &previous, 900, 0), 0.0, 1e-9);
}

void render_suite(void)
{
	T_RUN(test_render_sizes);
	T_RUN(test_render_usage_colors);
	T_RUN(test_render_cpu_usage);
}
