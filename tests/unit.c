#include "cbelt.h"
#include "cbelt_lib.h"

/* a header may name them without cbelt.h */
typedef struct Arena Arena;
typedef struct String8 String8;

#define CBELT_UNSAFE "tests: break the rules on purpose, to see them caught"

#ifndef NO_THREADS
#include <pthread.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

static u32 g_run, g_failed;
#define Check(c)                                                                                                       \
    do {                                                                                                               \
        g_run++;                                                                                                       \
        if (!(c)) {                                                                                                    \
            g_failed++;                                                                                                \
            printf("%s:%d: %s\n", __FILE__, __LINE__, #c);                                                             \
        }                                                                                                              \
    } while (0)

Slice(U32Slice, u32);
GrowingArray(U32Array, U32Slice, u32);

static volatile u64 g_sink;

/* What must end the program runs in a process of its own. Where there is no fork
 * (Windows, the web), tests/unit_each.sh starts this program once for each: with a
 * number it does only that one, and with `list` it says which there are */
#if defined(_WIN32) || defined(__EMSCRIPTEN__)
#define NO_FORK 1
#endif
typedef struct {
    char const *name;
    void (*fn)(void);
    b32 is_fine;   /* it must not end the program */
    b32 is_bounds; /* only where the compiler checks them */
} Alone;

#ifndef NO_FORK
static b32 ends_badly(void (*fn)(void)) {
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) {
        setrlimit(RLIMIT_CORE, &(struct rlimit){ 0 }); /* it is meant to crash */
        if (!freopen("/dev/null", "w", stderr))
            _exit(0);
        fn();
        _exit(0);
    }
    int status = 0;
    if (pid < 0 || waitpid(pid, &status, 0) != pid)
        return 0;
    return !(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}
#endif

/* read where the compiler can't see the index */
__attribute__((noinline)) static u32 slice_at(U32Slice s, usize i) {
    return s.v[i];
}
__attribute__((noinline)) static u8 str_at(String8 s, usize i) {
    return s.str[i];
}

static b32 all_are(u8 const *p, usize n, u8 byte) {
    for (usize i = 0; i < n; i++)
        if (p[i] != byte)
            return 0;
    return 1;
}

static void in_range(void) {
    Arena *a = ArenaAlloc(MB(1));
    g_sink = slice_at(U32SliceMake(a, 4), 3) + str_at(Str8Lit("abc"), 2);
}
static void slice_past_end(void) {
    g_sink = slice_at(U32SliceMake(ArenaAlloc(MB(1)), 4), 7);
}
static void string_past_end(void) {
    g_sink = str_at(Str8Prefix(Str8Lit("abcdef"), 3), 4);
}
static void count_wraps(void) {
    g_sink = (u64)PushArrayNoZero(ArenaAlloc(MB(1)), u64, ((usize)1 << 61) + 1);
}
static void size_wraps(void) {
    Arena *a = ArenaAlloc(MB(1));
    ArenaPushNoZero(a, 64);
    g_sink = (u64)ArenaPushNoZero(a, ~(usize)0 - 32);
}
static void scratch_full(void) {
    ArenaTemp t = ScratchGet(0, 0);
    PushArrayNoZero(t.arena, u8, GB(1));
    PushArrayNoZero(t.arena, u8, 1);
}
static void arena_full(void) {
    ArenaPushNoZero(ArenaAlloc(KB(4)), KB(4) + 1);
}
static void scratch_conflicts(void) {
    Arena *both[2] = { ScratchGet(0, 0).arena, 0 };
    both[1] = ScratchGet(both, 1).arena;
    ScratchGet(both, 2);
}
#if defined(__SANITIZE_ADDRESS__)
#define ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define ASAN 1
#endif
#endif
#ifdef ASAN
static void bare_pointer_into_next(void) {
    Arena *a = ArenaAlloc(MB(1));
    u32 *p = PushArray(a, u32, 4);
    PushArray(a, u32, 4);
    u32 volatile i = 4;
    g_sink = p[i];
}
static void after_release(void) {
    ArenaTemp t = ScratchGet(0, 0);
    u32 *p = PushArray(t.arena, u32, 4);
    ScratchRelease(t);
    g_sink = *(u32 volatile *)p;
}
static void after_big_release(void) {
    ArenaTemp t = ScratchGet(0, 0);
    u8 *p = PushArray(t.arena, u8, MB(16));
    ScratchRelease(t);
    g_sink = *(u8 volatile *)(p + MB(9));
}
#endif

static void test_arena(void) {
#ifdef CBELT_FILL
    Arena *filled = ArenaAlloc(MB(1));
    Check(all_are((u8 *)PushArrayNoZero(filled, u32, 100), 400, CBELT_FILL));
    ArenaRelease(filled);
#endif
    Arena *a = ArenaAlloc(MB(64));
    u64 *x = PushArray(a, u64, 100);
    b32 zero = 1;
    for (u32 i = 0; i < 100; i++)
        zero &= x[i] == 0;
    Check(zero);
    Check((usize)ArenaPushAlignedNoZero(a, 1, 64) % 64 == 0);

    ArenaTemp t = ArenaTempBegin(a);
    u8 *big = PushArrayNoZero(a, u8, MB(16));
    memset(big, 0xff, MB(16));
    ArenaTempEnd(t);
    Check(ArenaPos(a) == t.pos);
    big = PushArray(a, u8, MB(16)); /* zeroed though it was used and given back */
    Check(big[0] == 0 && big[MB(8)] == 0 && big[MB(16) - 1] == 0);

    ArenaClear(a);
    u32 *p0 = ArenaPushPackedNoZero(a, sizeof(u32) * 3, _Alignof(u32));
    u32 *p1 = ArenaPushPackedNoZero(a, sizeof(u32) * 5, _Alignof(u32));
    Check(p1 == p0 + 3);
    for (u32 i = 0; i < 8; i++)
        p0[i] = i;
    Check(p1[4] == 7);
    ArenaRelease(a);

    ArenaTemp s = ScratchGet(0, 0);
    ArenaTemp u = ScratchGet(&s.arena, 1);
    Check(s.arena != u.arena);
    ScratchRelease(u);
    ScratchRelease(s);
    ScratchThreadFree();

    Arena *full = ArenaAlloc(KB(4)); /* the last byte can be used */
    u8 *all = ArenaPushPackedNoZero(full, KB(4), 1);
    all[KB(4) - 1] = 1;
    Check(ArenaPos(full) == KB(4));
    ArenaRelease(full);
}

static void test_slice(void) {
    Arena *a = ArenaAlloc(MB(1));
    U32Slice s = U32SliceMake(a, 5);
    for (usize i = 0; i < s.count; i++)
        s.v[i] = (u32)i;
    U32Slice m = U32SliceSub(s, 1, 3);
    Check(m.count == 2 && m.v[0] == 1 && m.v[1] == 2);
    Check(U32SliceSub(s, 3, 99).count == 2);
    Check(U32SliceSub(s, 4, 2).count == 0);
    Check(U32SliceSub((U32Slice){ 0 }, 0, 9).count == 0);
    U32Array g = { 0 };
    Check(U32ArrayView(g).count == 0);
    for (u32 i = 0; i < 1000; i++)
        U32ArrayPush(a, &g, i);
    U32Slice all = U32ArrayView(g);
    b32 right = all.count == 1000;
    for (usize i = 0; i < all.count; i++)
        right &= all.v[i] == i;
    Check(right);
    ArenaRelease(a);
}

static void test_string(void) {
    Arena *a = ArenaAlloc(MB(1));
    String8 s = Str8Lit("  one two  ");
    Check(Str8Match(Str8Trim(s), Str8Lit("one two")));
    Check(Str8Match(Str8Substr(s, 2, 5), Str8Lit("one")));
    Check(Str8Substr(s, 99, 100).size == 0 && Str8Skip(s, 99).size == 0);
    Check(Str8FindSubstr(s, Str8Lit("two")) == 6);
    Check(Str8FindSubstr(s, Str8Lit("three")) == STR8_NOT_FOUND);
    Check(Str8FindByte(Str8(0, 0), 'x') == STR8_NOT_FOUND);
    String8 rest = Str8Lit("a,b");
    Check(Str8Match(Str8Eat(&rest, ','), Str8Lit("a")) && Str8Match(Str8Eat(&rest, ','), Str8Lit("b")) && !rest.size);
    Check(Str8Cmp(Str8Lit("a"), Str8Lit("ab")) < 0 && Str8Cmp(Str8Lit("b"), Str8Lit("ab")) > 0);

    String8List l = { 0 };
    Str8ListPush(a, &l, Str8Lit("x"));
    Str8ListPush(a, &l, Str8(0, 0));
    Str8ListPushF(a, &l, "%d", 42);
    l.total_size = 0; /* a list that lies about itself is still joined right */
    Check(Str8Match(Str8ListJoin(a, &l, Str8Lit("--")), Str8Lit("x----42")));
    String8List none = { 0 };
    Check(Str8ListJoin(a, &none, Str8Lit(",")).size == 0);

    Check(Str8Match(Str8F(a, "%s-%03d", "n", 7), Str8Lit("n-007")));
    Check(strcmp(Str8CStr(a, Str8Prefix(Str8Lit("hello"), 4)), "hell") == 0);
    Check(Str8Match(Str8PathJoin(a, Str8Lit("a/"), Str8Lit("b")), Str8Lit("a/b")));
    Check(Str8Match(Str8PathDir(Str8Lit("a/b/c")), Str8Lit("a/b")));
    Check(Str8Match(Str8PathBase(Str8Lit("a/b/c")), Str8Lit("c")));
    Check(Str8ToU64(Str8Lit("ff"), 16) == 255 && Str8ToI64(Str8Lit("-12x")) == -12);
    Check(Str8ToI64(Str8Lit("-9223372036854775808")) == INT64_MIN);
    ArenaRelease(a);
}

typedef struct {
    u8 few;
    u32 *numbers COUNTED(few);
} Small;

static int u32_order(void const *a, void const *b) {
    u32 x = *(u32 const *)a, y = *(u32 const *)b;
    return x < y ? -1 : x > y;
}

static u32 next_number(void) {
    static u32 n;
    return ++n;
}

static void test_once(void) {
    u32 fixed[3] = { 0 };
    Check(ArrayCount(fixed) == 3);
    Check(Min(next_number(), 5u) == 1 && next_number() == 2);
    Check(Clamp(1u, next_number(), 9u) == 3 && next_number() == 4);
    Check(Max(Min(3, 4), Min(1, 2)) == 3 && Min((u64)7, 8u) == 7);
}

static void test_bytes(void) {
    Arena *a = ArenaAlloc(MB(1));
    u8 id[4] = { 0xde, 0xad, 0x00, 0x0f };
    Buf b = BufMake(a, 24);
    BufStr(&b, Str8Lit("id "));
    BufU64(&b, 0);
    BufU64(&b, ~(u64)0);
    Check(Str8Match(BufDone(&b), Str8Lit("id 018446744073709551615")));
    String8 word = Str8Lit("abcdef");
    Check(Str8Match(Str8EatBytes(&word, 4), Str8Lit("abcd")) && Str8EatBytes(&word, 9).size == 2);
    u8 into[4];
    Str8Into(into, Str8Of(id));
    Check(MemMatch(into, id, 4));
    String8 made = Str8MakeNoZero(a, 2);
    made.str[0] = 'o';
    made.str[1] = 'k';
    Check(Str8Match(made, Str8Lit("ok")));

    Small small = { 0 };
    MakeCounted(a, small.numbers, small.few, 200);
    Check(small.few == 200 && small.numbers[199] == 0);
    U32Slice slice = U32SliceMake(a, 100);
    for (u32 i = 0; i < slice.count; i++)
        slice.v[i] = (i * 37) % 100;
    U32SliceSort(slice, u32_order);
    b32 sorted = 1;
    for (u32 i = 0; i < slice.count; i++)
        sorted &= slice.v[i] == i;
    Check(sorted);
    U32SliceSort((U32Slice){ 0 }, u32_order);
    SetCounted(small.numbers, small.few, U32SliceSub(slice, 0, 3));
    Check(small.few == 3 && small.numbers[2] == 2);
    String8 run = Str8MakeNoZero(a, 9);
    Str8Put(run, 0, Str8Lit("ab-------"));
    Str8Put(run, 7, Str8Lit("cd"));
    Check(Str8Match(run, Str8Lit("ab-----cd")));
    CutCounted(small.numbers, small.few, 9);
    CutCounted(small.numbers, small.few, 2);
    Check(small.few == 2);
    U32Slice copied = U32SliceCopy(a, slice);
    Check(copied.count == slice.count && copied.v != slice.v && copied.v[99] == slice.v[99]);
    Check(U32SliceCopy(a, (U32Slice){ 0 }).count == 0);
    U32SliceMove(slice, 1, 0, 99);
    Check(slice.v[1] == 0 && slice.v[99] == 98);
    u32 fixed[3] = { 3, 1, 2 };
    U32SliceSort(SliceOf(U32Slice, fixed), u32_order);
    Check(fixed[0] == 1 && fixed[2] == 3 && SliceOf(U32Slice, fixed).count == 3);
    Check(U32SliceMakeNoZero(a, 5).count == 5);
    Arena *mine = ArenaAlloc(MB(1));
    struct {
        u32 n;
        u32 *v COUNTED(n);
    } grows = { 0 };
    for (u32 i = 0; i < 1000; i++) {
        PushCountedInPlace(mine, grows.v, grows.n);
        Check(grows.v[grows.n - 1] == 0);
        grows.v[grows.n - 1] = i;
    }
    u32 *stays = grows.v;
    CutCounted(grows.v, grows.n, 10);
    PushCountedInPlace(mine, grows.v, grows.n);
    Check(grows.n == 11 && grows.v == stays && grows.v[9] == 9 && grows.v[10] == 0);
    CutCounted(grows.v, grows.n, 0);
    PushCountedInPlace(mine, grows.v, grows.n);
    Check(grows.n == 1 && grows.v[0] == 0);
    for (u32 i = 1; i < 1000; i++)
        PushCountedInPlace(mine, grows.v, grows.n);
    CutCounted(grows.v, grows.n, 500);
    CutCountedInPlace(mine, grows.v, grows.n, 600); /* what was cut before goes back, too */
    Check(grows.n == 500 && ArenaPos(mine) == 500 * sizeof(u32));
    CutCountedInPlace(mine, grows.v, grows.n, 0);
    Check(grows.n == 0 && ArenaPos(mine) == 0);
    PushCountedInPlace(mine, grows.v, grows.n);
    Check(grows.n == 1 && grows.v == stays);
    ArenaRelease(mine);
    Arena *unused = ArenaAlloc(MB(1));
    struct {
        u32 n;
        u32 *v COUNTED(n);
    } none = { 0 };
    CutCountedInPlace(unused, none.v, none.n, 0);
    ArenaPushNoZero(unused, 8);
    usize others = ArenaPos(unused);
    CutCountedInPlace(unused, none.v, none.n, 0); /* there is nothing to cut */
    U32Array empty = { 0 };
    U32ArrayCutInPlace(unused, &empty, 0);
    Check(none.n == 0 && ArenaPos(unused) == others);
    ArenaRelease(unused);
    u8 bytes[8];
    Buf on = BufOn(Str8Of(bytes));
    BufU64(&on, 1234);
    BufByte(&on, '.');
    Check(Str8Match(BufDone(&on), Str8Lit("1234.")));
    Arena *only = ArenaAlloc(MB(1));
    U32Array still = { 0 };
    u32 *first = U32ArrayPushInPlace(only, &still);
    for (u32 i = 1; i < 5000; i++)
        *U32ArrayPushInPlace(only, &still) = i;
    *first = 7;
    Check(still.count == 5000 && still.v[0] == 7 && still.v[4999] == 4999);
    U32ArrayCut(&still, 10);
    Check(*U32ArrayPushInPlace(only, &still) == 0 && still.count == 11);
    Check(&still.v[0] == first && still.v[9] == 9 && ArenaPos(only) == 11 * sizeof(u32));
    U32ArrayCutInPlace(only, &still, 4);
    Check(still.count == 4 && still.cap == 4 && ArenaPos(only) == 4 * sizeof(u32));
    U32ArrayCut(&still, 0);
    Check(U32ArrayPushInPlace(only, &still) == first && still.count == 1);
    ArenaRelease(only);
    ArenaRelease(a);
}

static void test_fits(void) {
    Arena *a = ArenaAlloc(KB(1));
    Check(ArenaFits(a, u8, KB(1)) && !ArenaFits(a, u8, KB(1) + 1));
    Check(ArenaFits(a, u64, 128) && !ArenaFits(a, u64, 129));
    Check(!ArenaFits(a, u64, ~(usize)0) && !ArenaFits(a, u64, ((usize)1 << 61) + 1)); /* 8 bytes, if it wrapped */
    ArenaPushPackedNoZero(a, 1, 1);
    Check(ArenaFits(a, u64, 127) && !ArenaFits(a, u64, 128) && !ArenaFits(a, u8, KB(1) - 7));
    PushArray(a, u64, 127);
    Check(ArenaPos(a) == KB(1) && ArenaFits(a, u8, 0) && !ArenaFits(a, u8, 1));
    ArenaRelease(a);
    Arena *big = ArenaAlloc(GB(2)); /* more than what is backed yet */
    usize left = big->cap / 2;
    Check(ArenaFits(big, u8, left) && PushArray(big, u8, left)[left - 1] == 0);
    ArenaRelease(big);
}

static void put_past_end(void) {
    Str8Put(Str8MakeNoZero(ArenaAlloc(MB(1)), 4), 2, Str8Lit("abc"));
}
static void moved_past_end(void) {
    U32SliceMove(U32SliceMake(ArenaAlloc(MB(1)), 4), 1, 0, 4);
}
static void grown_on_shared(void) {
    Arena *shared = ArenaAlloc(MB(1));
    U32Array a = { 0 };
    U32ArrayPushInPlace(shared, &a);
    ArenaPushNoZero(shared, 8);
    U32ArrayPushInPlace(shared, &a);
}
static void pushed_after_cut_on_shared(void) {
    Arena *shared = ArenaAlloc(MB(1));
    U32Array a = { 0 };
    U32ArrayPushInPlace(shared, &a);
    U32ArrayPushInPlace(shared, &a);
    ArenaPushNoZero(shared, 8);
    U32ArrayCut(&a, 1);
    U32ArrayPushInPlace(shared, &a);
}
static void cut_on_shared(void) {
    Arena *shared = ArenaAlloc(MB(1));
    U32Array a = { 0 };
    U32ArrayPushInPlace(shared, &a);
    ArenaPushNoZero(shared, 8);
    U32ArrayCutInPlace(shared, &a, 0);
}
static void pair_cut_on_shared(void) {
    Arena *shared = ArenaAlloc(MB(1));
    struct {
        u32 n;
        u32 *v COUNTED(n);
    } p = { 0 };
    ArenaPushNoZero(shared, 8);
    MakeCounted(shared, p.v, p.n, 4);
    CutCountedInPlace(shared, p.v, p.n, 2);
}
static void buffer_too_small(void) {
    Buf b = BufMake(ArenaAlloc(MB(1)), 3);
    BufStr(&b, Str8Lit("four"));
}
static void array_of_other_size(void) {
    u8 into[4];
    Str8Into(into, Str8Lit("abc"));
    g_sink = into[0];
}
static void count_too_big(void) {
    Small small = { 0 };
    MakeCounted(ArenaAlloc(MB(1)), small.numbers, small.few, 256);
}

typedef struct {
    u32 n, m;
    u32 *numbers COUNTED(n);
} Two;
__attribute__((unused)) static void count_of_another(void) {
    Two two = { 0 };
    MakeCounted(ArenaAlloc(MB(1)), two.numbers, two.m, 2);
}

static void pair_grown_on_shared(void) {
    Arena *shared = ArenaAlloc(MB(1));
    PushStruct(shared, u32);
    Two two = { 0 };
    PushCountedInPlace(shared, two.numbers, two.n);
}

HeapArray(Heaps, U32Slice, u32);
typedef struct Link Link;
struct Link {
    Link *next;
    u32 n;
};

static void heap(void) {
    Link *first = 0;
    for (u32 i = 0; i < 100; i++) {
        Link *l = HeapNew(Link);
        Check(!l->next && !l->n);
        l->n = i;
        l->next = first;
        first = l;
    }
    u32 sum = 0;
    while (first) {
        Link *next = first->next;
        sum += first->n;
        HeapRelease(first);
        first = next;
    }
    Check(sum == 4950);
    HeapRelease(0);
    Heaps a = { 0 };
    for (u32 i = 0; i < 1000; i++)
        HeapsPush(&a, i);
    Check(a.count == 1000 && a.v[999] == 999 && HeapsView(a).count == 1000);
    HeapsCut(&a, 10);
    HeapsPush(&a, 7);
    Check(a.count == 11 && a.v[9] == 9 && a.v[10] == 7);
    HeapsRelease(&a);
    Check(!a.count && !a.v && !a.cap);
    HeapsPush(&a, 3);
    Check(a.count == 1 && a.v[0] == 3);
    HeapsRelease(&a);
}
static void heap_past_end(void) {
    Heaps a = { 0 };
    HeapsPush(&a, 1);
    g_sink = a.v[g_sink ? 1 : a.count];
}

/* ---- several arrays with one count ---- */

typedef struct {
    u32 nodes, others;
    u32 *box COUNTED(nodes);
    u8 *changed COUNTED(nodes);
    u32 *more COUNTED(others);
} Tables;

static void make_tables(Tables *t, Arena *arena, usize n, b32 stops) {
    MakeTables(t->nodes, n) {
        MakeTable(arena, t->box);
        if (stops)
            break;
        MakeTable(arena, t->changed);
    }
}
static void test_tables(void) {
    Arena *a = ArenaAlloc(MB(1));
    Tables t = { 0 };
    make_tables(&t, a, 10, 0);
    Check(t.nodes == 10 && all_are((u8 *)t.box, 40, 0) && all_are(t.changed, 10, 0));
    for (u32 i = 0; i < t.nodes; i++)
        t.box[i] = 7, t.changed[i] = 7;
    Check(t.box[9] == 7 && t.changed[9] == 7);
    RemakeTable(a, t.changed, t.nodes);
    Check(t.nodes == 10 && t.changed[9] == 0 && t.box[9] == 7);
    make_tables(&t, a, 20, 1); /* left in the middle: then there are none */
    Check(t.nodes == 0);
    make_tables(&t, a, 0, 0);
    Check(t.nodes == 0);
    U32Slice whole = U32SliceMake(a, 5);
    whole.v[4] = 9;
    MakeTables(t.nodes, 5) {
        SetTable(t.box, whole);
        MakeTable(a, t.changed);
    }
    Check(t.nodes == 5 && t.box[4] == 9);
    MakeTables(t.others, 3) MakeTable(a, t.more);
    Check(t.others == 3 && t.more[2] == 0);
    ArenaRelease(a);
}
__attribute__((unused)) static void table_of_another_count(void) {
    Tables t = { 0 };
    Arena *a = ArenaAlloc(MB(1));
    MakeTables(t.others, 3) MakeTable(a, t.box);
}
static void tables_past_count(void) {
    Tables t = { 0 };
    make_tables(&t, ArenaAlloc(MB(1)), 10, 0);
    volatile u32 at = 10;
    g_sink = t.changed[at];
}
static void table_too_short(void) {
    Tables t = { 0 };
    Arena *a = ArenaAlloc(MB(1));
    MakeTables(t.nodes, 6) {
        SetTable(t.box, U32SliceMake(a, 5));
        MakeTable(a, t.changed);
    }
}
static void too_many_tables(void) {
    Tables t = { 0 };
    make_tables(&t, ArenaAlloc(GB(8)), (usize)1 << 32, 0);
}

/* ---- hash maps ---- */

enum {
    MAP_KEYS = 3000
};
static u32 map_random(u32 *state) {
    *state = *state * 1664525 + 1013904223;
    return *state >> 8;
}
/* many adds, and the same in a plain array: both have to agree */
static b32 map_agrees(Arena *arena, u32 round) {
    ArenaTemp t = ScratchGet(&arena, 1);
    U32Slice want = U32SliceMake(t.arena, MAP_KEYS);
    HashMap m = { .arena = arena, .most = round % 3 ? 0 : 700 };
    Str8HashMap s = { .arena = arena, .most = m.most };
    if (round % 4 == 1)
        HashMapReserve(&m, round * 50), Str8HashMapReserve(&s, round * 50);
    u64 step = (u64)1 << round % 50;
    u32 state = round + 1, count = 0;
    b32 is_right = 1;
    for (u32 i = 1; i <= MAP_KEYS; i++) {
        u32 k = map_random(&state) % (round % 2 ? MAP_KEYS : 600);
        b32 was = want.v[k] != 0, is_full = !was && m.most && count == m.most, is_new = 1, is_new_text = 1;
        u64 *n = HashMapAdd(&m, k * step, &is_new);
        u64 *of_text = Str8HashMapAdd(&s, Str8F(arena, "key %u", k), &is_new_text);
        is_right &= is_new == (!was && !is_full) && is_new_text == is_new;
        if (!n || !of_text) {
            is_right &= is_full && !n && !of_text;
            continue;
        }
        is_right &= !is_full && *n == want.v[k] && *of_text == want.v[k];
        *n = *of_text = want.v[k] = i;
        count += !was;
    }
    is_right &= m.count == count && s.count == count;
    for (u32 k = 0; k < MAP_KEYS; k++) {
        u64 *n = HashMapFind(&m, k * step), *of_text = Str8HashMapFind(&s, Str8F(arena, "key %u", k));
        is_right &= n ? *n == want.v[k] && want.v[k] : !want.v[k];
        is_right &= of_text ? *of_text == want.v[k] && want.v[k] : !want.v[k];
    }
    ScratchRelease(t);
    return is_right;
}
static void test_hash_maps(void) {
    Arena *a = ArenaAlloc(MB(16));
    HashMap none = { 0 };
    Str8HashMap no_text = { 0 };
    Check(!HashMapFind(&none, 0) && !HashMapFind(&none, 5) && !Str8HashMapFind(&no_text, Str8Lit("")));
    for (u32 round = 0; round < 60; round++) {
        ArenaClear(a);
        Check(map_agrees(a, round));
    }
    /* evenly spaced keys, as addresses are, and some that differ high up: found in few steps */
    for (u32 round = 0; round < 14; round++) {
        ArenaClear(a);
        HashMap even = { .arena = a };
        u32 slots = 1024u << round / 2, count = slots / 2 - slots / 16;
        u64 steps = 0, step = round % 2 ? 64 : (u64)1 << 40;
        for (u32 i = 0; i < count; i++)
            HashMapAdd(&even, ((u64)0x7f12 << 32) + i * step, 0);
        for (u32 i = 0, run = 0; i < even.room - 1; i++) {
            run = even.keys[i] ? run + 1 : 0;
            steps += run;
        }
        Check(steps / count < 16);
    }
    ArenaClear(a);
    HashMap m = { .arena = a };
    u64 *zero = HashMapAdd(&m, 0, 0), *last = HashMapAdd(&m, ~(u64)0, 0);
    Check(zero && last && zero != last && m.count == 2 && !HashMapFind(&m, 1));
    Str8HashMap s = { .arena = a };
    b32 is_new;
    Check(Str8HashMapAdd(&s, Str8Lit("b"), 0) && Str8HashMapAdd(&s, Str8Lit(""), 0) &&
          Str8HashMapAdd(&s, Str8Lit("a"), 0));
    Check(Str8HashMapAdd(&s, Str8Lit("b"), &is_new) && !is_new && s.count == 3);
    Check(Str8Match(s.items[0].key, Str8Lit("b")) && Str8Match(s.items[2].key, Str8Lit("a")));
    ArenaRelease(a);
}
#if defined(__linux__) && !defined(ASAN)
/* a line of /proc/self/status, in bytes */
static usize process_has(char const *what) {
    unsigned long long kb = 0;
    char line[200];
    FILE *f = fopen("/proc/self/status", "r");
    while (f && fgets(line, sizeof(line), f))
        if (strncmp(line, what, strlen(what)) == 0)
            sscanf(line + strlen(what), "%llu", &kb);
    if (f)
        fclose(f);
    return KB((usize)kb);
}
/* an arena of 512 GB takes as many addresses, not twice that. None so big is there to be used again */
static void arena_of_round_size(void) {
    usize most = process_has("VmSize:") + GB(600);
    struct rlimit limit = { most, most };
    if (setrlimit(RLIMIT_AS, &limit))
        abort();
    ArenaRelease(ArenaAlloc(GB(512)));
}
/* the limit counts what may be written to, as a system that doesn't overcommit does */
static void arena_under_limit(void) {
    usize most = process_has("VmData:") + MB(200); /* what the tests before have, and 200 MB */
    struct rlimit limit = { most, most };
    if (setrlimit(RLIMIT_DATA, &limit))
        abort();
    Arena *a = ArenaAlloc(GB(8)), *b = ArenaAlloc(GB(64));
    u8 *p = PushArray(a, u8, MB(50)), *q = PushArray(b, u8, MB(50));
    p[MB(50) - 1] = q[MB(50) - 1] = 1;
    ArenaClear(a);
    if (p[MB(40)] || !q[MB(50) - 1])
        abort();
    ArenaRelease(a), ArenaRelease(b);
}
#endif
static void map_without_arena(void) {
    HashMap m = { 0 };
    HashMapAdd(&m, 1, 0);
}

/* ---- mistakes real programs had, that show when they run ---- */

/* a compressor compared one byte more than there is. `last` was the check that was missing */
static usize match_length(String8 s, usize a, usize b, usize last) {
    usize n = 0;
    while (b + n < last && s.str[a + n] == s.str[b + n])
        n++;
    return n;
}
static void match_past_end(void) {
    String8 s = Str8Prefix(Str8Lit("abcabcabc"), 6);
    g_sink = match_length(s, 0, 3, s.size + 1);
}
static void match_to_the_end(void) {
    String8 s = Str8Prefix(Str8Lit("abcabcabc"), 6);
    g_sink = match_length(s, 0, 3, s.size);
}

/* room was made for the folders of the project, and written were those above them, too */
static void write_paths(u32 room, u32 count) {
    U32Slice paths = U32SliceMake(ArenaAlloc(MB(1)), room);
    for (u32 i = 0; i < count; i++)
        paths.v[i] = i;
    g_sink = paths.v[0];
}
static void more_paths_than_room(void) {
    write_paths(46, 145);
}
static void as_many_paths_as_room(void) {
    write_paths(46, 46);
}

/* written first, and counted after */
static void counted_after(void) {
    struct {
        u32 count;
        u32 *v COUNTED(count);
    } list = { 0 };
    list.v = PushArray(ArenaAlloc(MB(1)), u32, 8);
    volatile u32 at = list.count;
    list.v[at] = 1;
    list.count++;
    g_sink = list.count;
}

/* Whatever was done to an arena before, a zeroed push is zero. All that is pushed is
 * filled with junk, so what is wrongly taken for fresh is seen */
static u32 junk_random(u32 *state, u32 n) {
    *state = *state * 1664525u + 1013904223u;
    return (*state >> 8) % n;
}

static u8 *str8_zeroed(Arena *arena, usize n) {
    String8 s = Str8Make(arena, n); /* not Str8Make(...).str: see COUNTED */
    return s.str;
}

static void arenas_are_zeroed(void) {
    enum {
        MANY = 6
    };
    static usize const caps[] = { KB(1), KB(64), KB(64) + 1, MB(3), MB(40) };
    Arena *a[MANY] = { 0 };
    ArenaTemp mark[MANY] = { 0 };
    u32 state = 7, wrong = 0;
    for (u32 step = 0; step < 6000; step++) {
        u32 i = junk_random(&state, MANY);
        if (!a[i]) {
            a[i] = ArenaAlloc(caps[junk_random(&state, ArrayCount(caps))]);
            mark[i] = ArenaTempBegin(a[i]);
        }
        u32 what = junk_random(&state, 20);
        usize left = a[i]->cap - ArenaPos(a[i]);
        usize n = what < 2 ? junk_random(&state, MB(9)) : junk_random(&state, 300);
        if (left <= 128 && what < 16)
            continue;
        n = Min(n, left - Min(left, (usize)64));
        if (what == 19) {
            ArenaRelease(a[i]);
            a[i] = 0;
        } else if (what == 18) {
            ArenaClear(a[i]);
            mark[i] = ArenaTempBegin(a[i]);
        } else if (what == 17) {
            ArenaTempEnd(mark[i]);
        } else if (what == 16) {
            mark[i] = ArenaTempBegin(a[i]);
        } else if (what == 15) {
            memset(ArenaPushPackedNoZero(a[i], n, 1), 0xAA, n);
        } else if (what == 14) {
            u64 *p = PushStruct(a[i], u64);
            wrong += *p != 0;
            *p = ~(u64)0;
        } else {
            u8 *p = what % 3 == 0 ? PushArray(a[i], u8, n) : what % 3 == 1 ? ArenaPush(a[i], n) : str8_zeroed(a[i], n);
            wrong += !all_are(p, n, 0);
            memset(p, 0xAA, n);
        }
    }
    Check(wrong == 0);
    for (u32 i = 0; i < MANY; i++)
        if (a[i])
            ArenaRelease(a[i]);
}

/* Pushes small and big up to the very end of one, twice, with some of it let go between:
 * each byte can be written to and is zero at first */
static void arenas_that_fill(void) {
    enum {
        FULL = 30
    };
    for (u32 round = 0; round < 2; round++) {
        Arena *a = ArenaAlloc(MB(FULL) + 5);
        usize wrong = 0;
        for (u32 turn = 0; turn < 2; turn++) {
            u32 state = round + turn + 1;
            while (ArenaPos(a) < MB(FULL)) {
                usize left = MB(FULL) + 5 - ArenaPos(a);
                usize n = Min((usize)1 + junk_random(&state, junk_random(&state, 4) ? 5000 : MB(3)), left);
                u8 *p = ArenaPushPackedNoZero(a, n, 1);
                memset(p, 0x55, n);
            }
            wrong += ArenaPos(a) > MB(FULL) + 5;
            ArenaPopTo(a, MB(turn));
            u8 *p = PushArray(a, u8, MB(20));
            wrong += !all_are(p, MB(20), 0);
        }
        Check(wrong == 0);
        ArenaRelease(a);
    }
}

#ifndef NO_THREADS
/* arenas go from thread to thread, and each is one thread's at a time */
static void *arenas_of_a_thread(void *arg) {
    u32 state = (u32)(usize)arg;
    usize wrong = 0;
    u8 mine = (u8)(usize)arg;
    for (u32 i = 0; i < 3000; i++) {
        Arena *a = ArenaAlloc(junk_random(&state, 2) ? KB(4) : MB(1));
        usize n = 1 + junk_random(&state, 3000);
        u8 *p = PushArray(a, u8, n);
        wrong += !all_are(p, n, 0);
        memset(p, mine, n);
        ArenaTemp t = ScratchGet(0, 0);
        wrong += *PushStruct(t.arena, u64) != 0;
        ScratchRelease(t);
        wrong += !all_are(p, n, mine);
        ArenaRelease(a);
    }
    ScratchThreadFree();
    return (void *)wrong;
}

static void arenas_in_threads(void) {
    pthread_t threads[8];
    usize wrong = 0;
    for (usize i = 0; i < ArrayCount(threads); i++)
        pthread_create(&threads[i], 0, arenas_of_a_thread, (void *)(i + 1));
    for (usize i = 0; i < ArrayCount(threads); i++) {
        void *is = 0;
        pthread_join(threads[i], &is);
        wrong += (usize)is;
    }
    Check(wrong == 0);
}
#endif

#ifdef CBELT_COUNTS
#define HAS_BOUNDS 1
#else
#define HAS_BOUNDS 0
#endif
static Alone const g_alone[] = {
    { "match_to_the_end", match_to_the_end, 1, 0 },
    { "as_many_paths_as_room", as_many_paths_as_room, 1, 0 },
    { "pair_grown_on_shared", pair_grown_on_shared, 0, 0 },
    { "grown_on_shared", grown_on_shared, 0, 0 },
    { "pushed_after_cut_on_shared", pushed_after_cut_on_shared, 0, 0 },
    { "cut_on_shared", cut_on_shared, 0, 0 },
    { "pair_cut_on_shared", pair_cut_on_shared, 0, 0 },
    { "moved_past_end", moved_past_end, 0, 0 },
    { "put_past_end", put_past_end, 0, 0 },
    { "in_range", in_range, 1, 0 },
    { "count_wraps", count_wraps, 0, 0 },
    { "size_wraps", size_wraps, 0, 0 },
    { "arena_full", arena_full, 0, 0 },
    { "scratch_full", scratch_full, 0, 0 },
    { "buffer_too_small", buffer_too_small, 0, 0 },
    { "array_of_other_size", array_of_other_size, 0, 0 },
    { "count_too_big", count_too_big, 0, 0 },
    { "scratch_conflicts", scratch_conflicts, 0, 0 },
    { "heap_past_end", heap_past_end, 0, 1 },
    { "match_past_end", match_past_end, 0, 1 },
    { "more_paths_than_room", more_paths_than_room, 0, 1 },
    { "counted_after", counted_after, 0, 1 },
#ifdef CBELT_KNOWS_PAIRS
    { "count_of_another", count_of_another, 0, 1 },
    { "table_of_another_count", table_of_another_count, 0, 1 },
#endif
    { "slice_past_end", slice_past_end, 0, 1 },
    { "tables_past_count", tables_past_count, 0, 1 },
    { "too_many_tables", too_many_tables, 0, 0 },
    { "table_too_short", table_too_short, 0, 0 },
    { "map_without_arena", map_without_arena, 0, 0 },
#if defined(__linux__) && !defined(ASAN)
    { "arena_under_limit", arena_under_limit, 1, 0 },
    { "arena_of_round_size", arena_of_round_size, 1, 0 },
#endif
    { "string_past_end", string_past_end, 0, 1 },
#ifdef ASAN
    { "bare_pointer_into_next", bare_pointer_into_next, 0, 0 },
    { "after_release", after_release, 0, 0 },
    { "after_big_release", after_big_release, 0, 0 },
#endif
};

int main(int argc, char **argv) {
    u32 count = ArrayCount(g_alone);
    if (argc == 2 && strcmp(argv[1], "list") == 0) {
        for (u32 i = 0; i < count; i++)
            if (HAS_BOUNDS || !g_alone[i].is_bounds)
                printf("%u %s %s\n", i, g_alone[i].name, g_alone[i].is_fine ? "fine" : "ends");
        return 0;
    }
    if (argc == 2) {
        u32 which = (u32)atoi(argv[1]);
        if (which < count)
            g_alone[which].fn();
        return 0;
    }

    arenas_are_zeroed();
    arenas_that_fill();
#ifndef NO_THREADS
    arenas_in_threads();
#endif
    heap();
    test_once();
    test_bytes();
    test_arena();
    test_fits();
    test_slice();
    test_tables();
    test_hash_maps();
    test_string();
#ifndef NO_FORK
    for (u32 i = 0; i < count; i++) {
        if (!HAS_BOUNDS && g_alone[i].is_bounds)
            continue;
        b32 is_right = ends_badly(g_alone[i].fn) != g_alone[i].is_fine;
        if (!is_right)
            printf("%s\n", g_alone[i].name);
        Check(is_right);
    }
#endif
    printf("%u checks, %u failed\n", g_run, g_failed);
    return g_failed != 0;
}
