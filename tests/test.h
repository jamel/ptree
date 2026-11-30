/*
 * A small unit test framework, ported from pagestore. Each suite registers
 * its tests with T_RUN, and a test binary's main runs the suites:
 *
 *     int main(int argc, char **argv)
 *     {
 *             t_init(argc, argv);
 *             mem_suite();
 *             return t_done();
 *     }
 *
 * Run "prog" for every test or "prog test_name" for one. A failed check
 * prints to stderr and aborts the process.
 */

#pragma once

#include <inttypes.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "mem.h"

/* Read the optional test name from the command line. */
void t_init(int argc, char **argv);
/* Print the summary: returns 0, or 1 if the requested test name matched
 * nothing. */
int t_done(void);

/* Whether the test called name should run. */
bool t_select(const char *name);
/* Report that a test is starting. */
void t_begin(const char *name);
/* Report that a test has passed. */
void t_end(const char *name);

#define T_RUN(fn)                     \
	do {                          \
		if (t_select(#fn)) {  \
			t_begin(#fn); \
			fn();         \
			t_end(#fn);   \
		}                     \
	} while (0)

/* Print where and why a check failed, then abort. */
_Noreturn void t_fail(const char *file, int line, const char *fmt, ...)
	__attribute__((format(printf, 3, 4)));
/* Report a failed T_EQ or T_NE. */
_Noreturn void t_fail_eq(const char *file, int line, const char *op,
			 const char *as, const char *bs, uint64_t a,
			 uint64_t b);
/* Report a failed T_OK (cs is NULL) or T_ERR. */
_Noreturn void t_fail_err(const char *file, int line, const char *es,
			  const char *cs, int got, int want);
/* Report a failed T_MEMEQ with the first differing byte. */
_Noreturn void t_fail_mem(const char *file, int line, const char *as,
			  const char *bs, const void *a, const void *b,
			  size_t n);
/* Report a failed T_NEAR. */
_Noreturn void t_fail_near(const char *file, int line, const char *as,
			   const char *bs, double a, double b,
			   double tolerance);

#define T_FAIL(...) t_fail(__FILE__, __LINE__, __VA_ARGS__)

#define T_CHECK(c)                                        \
	do {                                              \
		if (!(c)) {                               \
			T_FAIL("T_CHECK(%s) failed", #c); \
		}                                         \
	} while (0)

#define T_EQ(a, b)                                                          \
	do {                                                                \
		uint64_t t_a_ = (uint64_t)(a);                              \
		uint64_t t_b_ = (uint64_t)(b);                              \
		if (t_a_ != t_b_) {                                         \
			t_fail_eq(__FILE__, __LINE__, "T_EQ", #a, #b, t_a_, \
				  t_b_);                                    \
		}                                                           \
	} while (0)

#define T_NE(a, b)                                                          \
	do {                                                                \
		uint64_t t_a_ = (uint64_t)(a);                              \
		uint64_t t_b_ = (uint64_t)(b);                              \
		if (t_a_ == t_b_) {                                         \
			t_fail_eq(__FILE__, __LINE__, "T_NE", #a, #b, t_a_, \
				  t_b_);                                    \
		}                                                           \
	} while (0)

#define T_OK(e)                                                            \
	do {                                                               \
		int t_e_ = (e);                                            \
		if (t_e_ != 0) {                                           \
			t_fail_err(__FILE__, __LINE__, #e, NULL, t_e_, 0); \
		}                                                          \
	} while (0)

/* Pass the error value returned directly by the call. */
#define T_ERR(e, code)                                                         \
	do {                                                                   \
		int t_e_ = (e);                                                \
		int t_c_ = (code);                                             \
		if (t_e_ != t_c_) {                                            \
			t_fail_err(__FILE__, __LINE__, #e, #code, t_e_, t_c_); \
		}                                                              \
	} while (0)

#define T_MEMEQ(a, b, n)                                                   \
	do {                                                               \
		const void *t_a_ = (a);                                    \
		const void *t_b_ = (b);                                    \
		size_t t_n_ = (n);                                         \
		if (t_n_ != 0 && memcmp(t_a_, t_b_, t_n_) != 0) {          \
			t_fail_mem(__FILE__, __LINE__, #a, #b, t_a_, t_b_, \
				   t_n_);                                  \
		}                                                          \
	} while (0)

#define T_STREQ(a, b)                                     \
	do {                                              \
		const char *t_a_ = (a);                   \
		const char *t_b_ = (b);                   \
		if (strcmp(t_a_, t_b_) != 0) {            \
			T_FAIL("T_STREQ(%s, %s) failed\n" \
			       "    left:  \"%s\"\n"      \
			       "    right: \"%s\"",       \
			       #a, #b, t_a_, t_b_);       \
		}                                         \
	} while (0)

/* Checks that s contains sub. */
#define T_CONTAINS(s, sub)                                   \
	do {                                                 \
		const char *t_s_ = (s);                      \
		const char *t_sub_ = (sub);                  \
		if (strstr(t_s_, t_sub_) == NULL) {          \
			T_FAIL("T_CONTAINS(%s, %s) failed\n" \
			       "    text: \"%s\"\n"          \
			       "    want: \"%s\"",           \
			       #s, #sub, t_s_, t_sub_);      \
		}                                            \
	} while (0)

/* Checks that doubles a and b differ by at most tolerance. */
#define T_NEAR(a, b, tolerance)                                             \
	do {                                                                \
		double t_a_ = (a);                                          \
		double t_b_ = (b);                                          \
		double t_tol_ = (tolerance);                                \
		if (!(t_a_ - t_b_ <= t_tol_ && t_b_ - t_a_ <= t_tol_)) {    \
			t_fail_near(__FILE__, __LINE__, #a, #b, t_a_, t_b_, \
				    t_tol_);                                \
		}                                                           \
	} while (0)

/*
 * Creates a directory under TMPDIR, or /tmp by default. Remove it with
 * t_tmpdir_free.
 */
char *t_tmpdir(void);

/*
 * Deletes the directory and everything in it, then frees dir. A missing
 * directory is fine. Removal errors abort the test.
 */
void t_tmpdir_free(char *dir);

/* buff_new for tests: running out of memory aborts the test. */
buff_t *t_buff_new(mem_tag_t tag, size_t cap);
