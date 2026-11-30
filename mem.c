#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mem.h"

/* Grow by doubling so repeated growth stays cheap. */
int buff_reserve(buff_t *buff, size_t size)
{
	if (size <= buff->cap) {
		return 0;
	}

	size_t cap = buff->cap ? buff->cap : 4096;
	while (cap < size) {
		cap *= 2;
	}

	char *data = realloc(buff->data, cap);
	if (!data) {
		return ENOMEM;
	}

	buff->data = data;
	buff->cap = cap;

	return 0;
}

void buff_free(buff_t *buff)
{
	free(buff->data);
	*buff = (buff_t){ 0 };
}

int buff_append(buff_t *buff, const char *data, size_t n)
{
	int rv = buff_reserve(buff, buff->len + n + 1);
	if (rv != 0) {
		return rv;
	}

	memcpy(buff->data + buff->len, data, n);
	buff->len += n;
	buff->data[buff->len] = '\0';

	return 0;
}

/* Format into the spare capacity, and again after growing if it didn't fit. */
int buff_printf(buff_t *buff, const char *fmt, ...)
{
	int rv = buff_reserve(buff, buff->len + 1);
	if (rv != 0) {
		return rv;
	}

	va_list args;
	va_start(args, fmt);
	int n = vsnprintf(buff->data + buff->len, buff->cap - buff->len, fmt,
			  args);
	va_end(args);

	if (n < 0) {
		buff->data[buff->len] = '\0';
		return errno;
	}

	if ((size_t)n >= buff->cap - buff->len) {
		rv = buff_reserve(buff, buff->len + (size_t)n + 1);
		if (rv != 0) {
			buff->data[buff->len] = '\0';
			return rv;
		}

		va_start(args, fmt);
		vsnprintf(buff->data + buff->len, buff->cap - buff->len, fmt,
			  args);
		va_end(args);
	}

	buff->len += (size_t)n;

	return 0;
}
