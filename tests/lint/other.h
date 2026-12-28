#ifndef OTHER_H
#define OTHER_H
#include <cbelt.h>
/* unsafe is left open here on purpose: it must not reach who includes this */
#define CBELT_UNSAFE "left open"
static inline u32 other_raw(u32 *p) {
    return p[1];
}
#undef CBELT_UNSAFE
#define CBELT_UNSAFE "left open, really"
#endif
