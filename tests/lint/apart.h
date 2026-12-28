#ifndef APART_H
#define APART_H
#include <stdint.h>
/* a header that knows nothing of cbelt */
void apart_plain(uint32_t a);
uint64_t apart_long(void const *p, uint32_t n);
void apart_wrong(uint32_t a);
void apart_none(void);
#endif
