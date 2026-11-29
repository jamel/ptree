/*
 * The parts of the macOS backend that its tests call directly.
 */

#pragma once

#include <stddef.h>

/*
 * Rewrite a KERN_PROCARGS2 buffer in place so that it starts with the
 * arguments, NUL-separated with no trailing NUL, and return their length, with
 * '\0' written there. The buffer holds argc, the executable path, NUL padding,
 * argc NUL-terminated arguments, then the environment, but it may end anywhere.
 * data has room for len + 1 bytes.
 */
size_t procargs_args(char *data, size_t len);
