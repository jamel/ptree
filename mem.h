#pragma once

#include <stddef.h>

/* Growable storage. The owner frees data and may reuse its capacity. */
typedef struct {
	char *data;
	size_t len, cap;
} buff_t;

/* Running out of memory prints an error and exits. */
void *xrealloc(void *data, size_t size);
void buff_reserve(buff_t *buff, size_t size);
void buff_free(buff_t *buff);
