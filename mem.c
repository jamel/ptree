#include <errno.h>
#include <stdlib.h>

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
