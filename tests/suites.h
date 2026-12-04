#pragma once

/* Run the tests of buff_t in mem.c. */
void mem_suite(void);
/* Run the tests of the process table in snapshot.c. */
void snapshot_suite(void);
/* Run the tests of collect.c. */
void collect_suite(void);
/* Run the tests of render.c. */
void render_suite(void);
/* Run the tests of command-line parsing in opts.c. */
void opts_suite(void);
/* Run the shared process backend tests. */
void proc_suite(void);
/* Run the tests of the OS backend that build/tests/utest-os links. */
void backend_suite(void);
