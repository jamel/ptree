#include <stdio.h>
#include <stdlib.h>

#include "mem.h"

/* Running out of memory is not recoverable here: report it and stop. */
void *xrealloc(void *data, size_t size)
{
	data = realloc(data, size);
	if (!data) {
		fputs("ptree: out of memory\n", stderr);
		exit(1);
	}

	return data;
}

/* Make room for at least size bytes, doubling so repeated growth stays cheap. */
void buff_reserve(buff_t *buff, size_t size)
{
	if (size <= buff->cap) {
		return;
	}

	size_t cap = buff->cap ? buff->cap : 4096;
	while (cap < size) {
		cap *= 2;
	}
	buff->data = xrealloc(buff->data, cap);
	buff->cap = cap;
}

void buff_free(buff_t *buff)
{
	free(buff->data);
	*buff = (buff_t){ 0 };
}
