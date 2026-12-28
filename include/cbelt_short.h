#ifndef CBELT_SHORT_H
#define CBELT_SHORT_H

/* The short names of the base layer, for programs. Not for the headers of
 * a library: they may clash with somebody else's. */

#include "cbelt.h"

#define b_true  1
#define b_false 0
#define null    ((void *)0)

#define internal static
#define global   static

/* Each argument is evaluated once, so Min(n, ReadSome(c)) reads once. For what
 * must be a constant (an array's size) there is MinConst */
#define Min(a, b)              CbeltPick(<, a, b, __COUNTER__)
#define Max(a, b)              CbeltPick(>, a, b, __COUNTER__)
#define Clamp(lo, x, hi)       Min(Max(lo, x), hi)
#define MinConst(a, b)         ((a) < (b) ? (a) : (b))
#define MaxConst(a, b)         ((a) > (b) ? (a) : (b))
#define CbeltPick(is, a, b, n) CbeltPick2(is, a, b, n)
#define CbeltPick2(is, a, b, n)                                                                                        \
    __extension__({                                                                                                    \
        __auto_type cbelt_a##n = (a);                                                                                  \
        __auto_type cbelt_b##n = (b);                                                                                  \
        cbelt_a##n is cbelt_b##n ? cbelt_a##n : cbelt_b##n;                                                            \
    })
#define ArrayCount(a)     (sizeof(a) / sizeof((a)[0]))
#define AlignUpPow2(x, p) (((x) + ((p) - 1)) & ~((usize)(p) - 1))
#define IsPow2(x)         ((x) != 0 && ((x) & ((x) - 1)) == 0)

#define KB(n) ((u64)(n) * 1024ULL)
#define MB(n) ((u64)(n) * 1024ULL * 1024ULL)
#define GB(n) ((u64)(n) * 1024ULL * 1024ULL * 1024ULL)

#define Assert(c)                                                                                                      \
    do {                                                                                                               \
        if (!(c))                                                                                                      \
            __builtin_trap();                                                                                          \
    } while (0)
#define Unused(x)   ((void)(x))
#define Likely(x)   __builtin_expect(!!(x), 1)
#define Unlikely(x) __builtin_expect(!!(x), 0)

#define MemZero(p, n)     __builtin_memset((p), 0, (n))
#define MemSet(p, v, n)   __builtin_memset((p), (v), (n))
#define MemCopy(d, s, n)  __builtin_memcpy((d), (s), (n))
#define MemMove(d, s, n)  __builtin_memmove((d), (s), (n))
#define MemMatch(a, b, n) (__builtin_memcmp((a), (b), (n)) == 0)
#define MemCmp(a, b, n)   __builtin_memcmp((a), (b), (n))

/* intrusive singly linked queue: first/last pointers, node->next */
#define SLLQueuePush(f, l, n)                                                                                          \
    ((f) == 0 ? ((f) = (l) = (n), (n)->next = 0) : ((l)->next = (n), (l) = (n), (n)->next = 0))

#endif /* CBELT_SHORT_H */
