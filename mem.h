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
