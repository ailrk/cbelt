/* How long allocation takes, next to plain malloc: `just bench`. The best of several
 * rounds, in nanoseconds for one. */
#define _POSIX_C_SOURCE 199309L
#include <cbelt.h>
#include <cbelt_lib.h>

#define CBELT_UNSAFE "a benchmark: malloc, to compare with, and clocks"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct Node Node;
struct Node {
    Node *next;
    u64 value[5];
};
CBELT_SLICE(IntSlice, u32);
CBELT_HEAP_ARRAY(Ints, IntSlice, u32);
CBELT_ARRAY(ArenaInts, IntSlice, u32);

static void *volatile g_sink; /* so that nothing is optimized away */

static f64 now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (f64)t.tv_sec * 1e9 + (f64)t.tv_nsec;
}

#define BENCH(name, n, ...)                                                                                            \
    do {                                                                                                               \
        f64 best = 1e18;                                                                                               \
        for (u32 round = 0; round < 9; round++) {                                                                      \
            f64 from = now();                                                                                          \
            for (u32 i = 0; i < (n); i++)                                                                              \
                __VA_ARGS__                                                                                            \
            best = Min(best, (now() - from) / (n));                                                                    \
        }                                                                                                              \
        printf("%-52s %10.1f ns\n", name, best);                                                                       \
    } while (0)

int main(void) {
    enum {
        LIVE = 1000
    };
    static Node *live[LIVE];
    static Arena *arenas[LIVE];

    puts("one arena, made, used for 10 nodes, and released");
    static usize const caps[] = { KB(4), KB(64), MB(1), GB(4) };
    static char const *const names[] = { "  room for 4 KB", "  room for 64 KB", "  room for 1 MB", "  room for 4 GB" };
    for (u32 c = 0; c < ArrayCount(caps); c++)
        BENCH(names[c], 20000, {
            Arena *a = ArenaAlloc(caps[c]);
            for (u32 k = 0; k < 10; k++)
                g_sink = PushStruct(a, Node);
            ArenaRelease(a);
        });
    BENCH("  1000 at once, room for 4 KB", 20, {
        for (u32 k = 0; k < LIVE; k++) {
            arenas[k] = ArenaAlloc(KB(4));
            g_sink = PushStruct(arenas[k], Node);
        }
        for (u32 k = 0; k < LIVE; k++)
            ArenaRelease(arenas[k]);
    });
    BENCH("  1000 at once, by malloc and free, for comparison", 20, {
        for (u32 k = 0; k < LIVE; k++) {
            live[k] = malloc(KB(4) + 64);
            live[k]->next = 0;
        }
        for (u32 k = 0; k < LIVE; k++)
            free(live[k]);
    });
    BENCH("  10 nodes by malloc and free, for comparison", 20000, {
        for (u32 k = 0; k < 10; k++) {
            live[k] = calloc(1, sizeof(Node));
            g_sink = live[k];
        }
        for (u32 k = 0; k < 10; k++)
            free(live[k]);
    });

    MemZero(live, sizeof(live));

    puts("pushing");
    Arena *a = ArenaAlloc(GB(4));
    BENCH("  a node of 48 bytes", 1000000, {
        g_sink = PushStruct(a, Node);
        if (i % 10000 == 9999)
            ArenaClear(a);
    });
    BENCH("  the same, 5 MB of it before it is cleared", 1000000, {
        g_sink = PushStruct(a, Node);
        if (i % 100000 == 99999)
            ArenaClear(a);
    });
    BENCH("  an array of 1 to 16 numbers", 1000000, {
        g_sink = PushArray(a, u32, (i & 15) + 1);
        if (i % 10000 == 9999)
            ArenaClear(a);
    });
    BENCH("  1 MB, zeroed, in memory used before", 200, {
        g_sink = PushArray(a, u8, MB(1));
        ArenaClear(a);
    });
    ArenaRelease(a);
    BENCH("  64 MB, zeroed, in new memory", 4, {
        Arena *big = ArenaAlloc(GB(1));
        g_sink = PushArray(big, u8, MB(64));
        for (usize at = 0; at < MB(64); at += KB(4))
            ((u8 *)g_sink)[at] = 1;
        ArenaRelease(big);
    });
    BENCH("  scratch, one node in it, and its release", 1000000, {
        ArenaTemp t = ScratchGet(0, 0);
        g_sink = PushStruct(t.arena, Node);
        ScratchRelease(t);
    });

    puts("the heap");
    BENCH("  HeapNew and HeapRelease of a node", 1000000, {
        Node *n = HeapNew(Node);
        g_sink = n;
        HeapRelease(n);
    });
    BENCH("  the same, 1000 of them alive", 1000000, {
        u32 at = (i * 7919u) % LIVE;
        HeapRelease(live[at]);
        live[at] = HeapNew(Node);
    });
    for (u32 k = 0; k < LIVE; k++) {
        HeapRelease(live[k]);
        live[k] = 0;
    }
    BENCH("  malloc and memset, 1000 of them alive", 1000000, {
        u32 at = (i * 7919u) % LIVE;
        free(live[at]);
        live[at] = malloc(sizeof(Node));
        memset(live[at], 0, sizeof(Node));
    });
    for (u32 k = 0; k < LIVE; k++)
        free(live[k]);
    BENCH("  an array on the heap, 1000 numbers appended", 2000, {
        Ints v = { 0 };
        for (u32 k = 0; k < 1000; k++)
            IntsPush(&v, k);
        g_sink = v.v;
        IntsRelease(&v);
    });
    BENCH("  an array in scratch, 1000 numbers pushed", 2000, {
        ArenaTemp t = ScratchGet(0, 0);
        ArenaInts v = { 0 };
        for (u32 k = 0; k < 1000; k++)
            ArenaIntsPush(t.arena, &v, k);
        g_sink = v.v;
        ScratchRelease(t);
    });
    return 0;
}
