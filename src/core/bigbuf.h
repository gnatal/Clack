#ifndef CLACK_CORE_BIGBUF_H
#define CLACK_CORE_BIGBUF_H

#include <stddef.h>

void *bigbuf_alloc(size_t size);
void bigbuf_free(void *ptr);

#endif
