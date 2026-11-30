#pragma once

#include <stddef.h>

/* Growable storage. The owner frees data and may reuse its capacity. */
typedef struct {
	char *data;
	size_t len, cap;
} buff_t;

/* Make room for at least size bytes: 0, or ENOMEM with buff unchanged. */
int buff_reserve(buff_t *buff, size_t size);
/* Free data and zero the buffer. */
void buff_free(buff_t *buff);
/* Append n bytes, keeping data NUL-terminated: 0 or ENOMEM. */
int buff_append(buff_t *buff, const char *data, size_t n);
/* Append printf output, keeping data NUL-terminated: 0, ENOMEM, or the errno
 * of a failed vsnprintf. */
int buff_printf(buff_t *buff, const char *fmt, ...)
	__attribute__((format(printf, 2, 3)));
