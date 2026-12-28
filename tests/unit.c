#include "cbelt.h"
#include "cbelt_lib.h"

/* a header may name them without cbelt.h */
typedef struct Arena Arena;
typedef struct String8 String8;

#define CBELT_UNSAFE "tests: break the rules on purpose, to see them caught"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

global u32 g_run, g_failed;
#define Check(c)                                                                                                       \
    do {                                                                                                               \
        g_run++;                                                                                                       \
        if (!(c)) {                                                                                                    \
            g_failed++;                                                                                                \
            printf("%s:%d: %s\n", __FILE__, __LINE__, #c);                                                             \
        }                                                                                                              \
    } while (0)

CBELT_SLICE(U32Slice, u32);
CBELT_ARRAY(U32Array, U32Slice, u32);

global volatile u64 g_sink;

/* fn in a process of its own: did it end badly? */
internal b32 crashes(void (*fn)(void)) {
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
        return b_false;
    return !(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

/* read where the compiler can't see the index */
__attribute__((noinline)) internal u32 slice_at(U32Slice s, usize i) {
    return s.v[i];
}
__attribute__((noinline)) internal u8 str_at(String8 s, usize i) {
    return s.str[i];
}

internal void in_range(void) {
    Arena *a = ArenaAlloc(MB(1));
    g_sink = slice_at(U32SliceMake(a, 4), 3) + str_at(Str8Lit("abc"), 2);
}
internal void slice_past_end(void) {
    g_sink = slice_at(U32SliceMake(ArenaAlloc(MB(1)), 4), 7);
}
internal void string_past_end(void) {
    g_sink = str_at(Str8Prefix(Str8Lit("abcdef"), 3), 4);
}
internal void count_wraps(void) {
    g_sink = (u64)PushArrayNoZero(ArenaAlloc(MB(1)), u64, ((usize)1 << 61) + 1);
}
internal void size_wraps(void) {
    Arena *a = ArenaAlloc(MB(1));
    ArenaPushNoZero(a, 64);
    g_sink = (u64)ArenaPushNoZero(a, ~(usize)0 - 32);
}
internal void arena_full(void) {
    ArenaPushNoZero(ArenaAlloc(KB(4)), KB(4) + 1);
}
internal void scratch_conflicts(void) {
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
internal void bare_pointer_into_next(void) {
    Arena *a = ArenaAlloc(MB(1));
    u32 *p = PushArray(a, u32, 4);
    PushArray(a, u32, 4);
    u32 volatile i = 4;
    g_sink = p[i];
}
internal void after_release(void) {
    ArenaTemp t = ScratchGet(0, 0);
    u32 *p = PushArray(t.arena, u32, 4);
    ScratchRelease(t);
    g_sink = *(u32 volatile *)p;
}
internal void after_big_release(void) {
    ArenaTemp t = ScratchGet(0, 0);
    u8 *p = PushArray(t.arena, u8, MB(16));
    ScratchRelease(t);
    g_sink = *(u8 volatile *)(p + MB(9));
}
#endif

internal void test_arena(void) {
    Arena *a = ArenaAlloc(MB(64));
    u64 *x = PushArray(a, u64, 100);
    b32 zero = b_true;
    for (u32 i = 0; i < 100; i++)
        zero &= x[i] == 0;
    Check(zero);
    Check((usize)ArenaPushAlignedNoZero(a, 1, 64) % 64 == 0);

    ArenaTemp t = ArenaTempBegin(a);
    u8 *big = PushArrayNoZero(a, u8, MB(16));
    MemSet(big, 0xff, MB(16));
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

internal void test_slice(void) {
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

internal void test_string(void) {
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
    Check(Str8IsHex(Str8Lit("0af")) && !Str8IsHex(Str8Lit("0AF")) && !Str8IsHex(Str8(0, 0)));
    ArenaRelease(a);
}

typedef struct {
    u8 few;
    u32 *numbers COUNTED(few);
} Small;

internal int u32_order(void const *a, void const *b) {
    u32 x = *(u32 const *)a, y = *(u32 const *)b;
    return x < y ? -1 : x > y;
}

internal u32 next_number(void) {
    static u32 n;
    return ++n;
}

internal void test_once(void) {
    u32 fixed[MaxConst(2, 3)] = { 0 };
    Check(ArrayCount(fixed) == 3);
    Check(Min(next_number(), 5u) == 1 && next_number() == 2);
    Check(Clamp(1u, next_number(), 9u) == 3 && next_number() == 4);
    Check(Max(Min(3, 4), Min(1, 2)) == 3 && Min((u64)7, 8u) == 7);
}

internal void test_bytes(void) {
    Arena *a = ArenaAlloc(MB(1));
    u8 id[4] = { 0xde, 0xad, 0x00, 0x0f };
    Buf b = BufMake(a, 33);
    BufStr(&b, Str8Lit("id "));
    BufHex(&b, Str8Of(id));
    BufByte(&b, ' ');
    BufU64(&b, 0);
    BufU64(&b, ~(u64)0);
    Check(Str8Match(BufDone(&b), Str8Lit("id dead000f 018446744073709551615")));
    Buf le = BufMake(a, 12);
    BufLE(&le, 0x01020304, 4);
    BufLE(&le, ~(u64)1, 8);
    String8 s = BufDone(&le);
    Check(s.size == 12 && s.str[0] == 4 && s.str[3] == 1);
    Check(Str8EatLE(&s, 4) == 0x01020304 && Str8EatLE(&s, 8) == ~(u64)1 && !s.size);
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
    b32 sorted = b_true;
    for (u32 i = 0; i < slice.count; i++)
        sorted &= slice.v[i] == i;
    Check(sorted);
    U32SliceSort((U32Slice){ 0 }, u32_order);
    SetCounted(small.numbers, small.few, U32SliceSub(slice, 0, 3));
    Check(small.few == 3 && small.numbers[2] == 2);
    String8 run = Str8MakeNoZero(a, 9);
    Str8Put(run, 0, Str8Lit("ab-------"));
    Str8Run(run, 2, 0, 6);
    Check(Str8Match(run, Str8Lit("abababab-")));
    Str8Run(run, 0, 7, 2);
    Check(Str8Match(run, Str8Lit("b-ababab-")));
    Check(Str8Load32(run, 5) == Str8Load32(Str8Lit("bab-"), 0) || run.str[5] != 'b');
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
    Room room = { 0 };
    String8 one = RoomFor(&room, MB(1), 100);
    one.str[99] = 1;
    String8 two = RoomFor(&room, MB(1), 100000);
    two.str[99999] = 2;
    Check(one.str == two.str && two.size == 100000 && RoomFor(&room, MB(1), 3).size == 3);
    RoomRelease(&room);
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
    ArenaRelease(mine);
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
    ArenaRelease(only);
    ArenaRelease(a);
}

internal void load_past_end(void) {
    g_sink = Str8Load32(Str8Lit("abcde"), 2);
}
internal void put_past_end(void) {
    Str8Put(Str8MakeNoZero(ArenaAlloc(MB(1)), 4), 2, Str8Lit("abc"));
}
internal void run_past_end(void) {
    Str8Run(Str8MakeNoZero(ArenaAlloc(MB(1)), 4), 1, 0, 4);
}
internal void room_too_small(void) {
    Room room = { 0 };
    RoomFor(&room, 10, 11);
}
internal void moved_past_end(void) {
    U32SliceMove(U32SliceMake(ArenaAlloc(MB(1)), 4), 1, 0, 4);
}
internal void grown_on_shared(void) {
    Arena *shared = ArenaAlloc(MB(1));
    U32Array a = { 0 };
    U32ArrayPushInPlace(shared, &a);
    ArenaPushNoZero(shared, 8);
    U32ArrayPushInPlace(shared, &a);
}
internal void buffer_too_small(void) {
    Buf b = BufMake(ArenaAlloc(MB(1)), 3);
    BufStr(&b, Str8Lit("four"));
}
internal void number_past_end(void) {
    String8 s = Str8Lit("abc");
    g_sink = Str8EatLE(&s, 4);
}
internal void array_of_other_size(void) {
    u8 into[4];
    Str8Into(into, Str8Lit("abc"));
    g_sink = into[0];
}
internal void count_too_big(void) {
    Small small = { 0 };
    MakeCounted(ArenaAlloc(MB(1)), small.numbers, small.few, 256);
}

typedef struct {
    u32 n, m;
    u32 *numbers COUNTED(n);
} Two;
internal void count_of_another(void) {
    Two two = { 0 };
    MakeCounted(ArenaAlloc(MB(1)), two.numbers, two.m, 2);
}

internal void pair_grown_on_shared(void) {
    Arena *shared = ArenaAlloc(MB(1));
    PushStruct(shared, u32);
    Two two = { 0 };
    PushCountedInPlace(shared, two.numbers, two.n);
}

CBELT_HEAP_ARRAY(Heaps, U32Slice, u32);
typedef struct Link Link;
struct Link {
    Link *next;
    u32 n;
};

internal void heap(void) {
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
        HeapFree(first);
        first = next;
    }
    Check(sum == 4950);
    HeapFree(0);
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
internal void heap_past_end(void) {
    Heaps a = { 0 };
    HeapsPush(&a, 1);
    g_sink = a.v[g_sink ? 1 : a.count];
}

/* ---- mistakes real programs had, that show when they run ---- */

/* a compressor compared one byte more than there is. `last` was the check that was missing */
internal usize match_length(String8 s, usize a, usize b, usize last) {
    usize n = 0;
    while (b + n < last && s.str[a + n] == s.str[b + n])
        n++;
    return n;
}
internal void match_past_end(void) {
    String8 s = Str8Prefix(Str8Lit("abcabcabc"), 6);
    g_sink = match_length(s, 0, 3, s.size + 1);
}
internal void match_to_the_end(void) {
    String8 s = Str8Prefix(Str8Lit("abcabcabc"), 6);
    g_sink = match_length(s, 0, 3, s.size);
}

/* room was made for the folders of the project, and written were those above them, too */
internal void write_paths(u32 room, u32 count) {
    U32Slice paths = U32SliceMake(ArenaAlloc(MB(1)), room);
    for (u32 i = 0; i < count; i++)
        paths.v[i] = i;
    g_sink = paths.v[0];
}
internal void more_paths_than_room(void) {
    write_paths(46, 145);
}
internal void as_many_paths_as_room(void) {
    write_paths(46, 46);
}

/* written first, and counted after */
internal void counted_after(void) {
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
internal u32 junk_random(u32 *state, u32 n) {
    *state = *state * 1664525u + 1013904223u;
    return (*state >> 8) % n;
}

internal b32 all_are(u8 const *p, usize n, u8 byte) {
    for (usize i = 0; i < n; i++)
        if (p[i] != byte)
            return b_false;
    return b_true;
}

internal void arenas_are_zeroed(void) {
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
            MemSet(ArenaPushPackedNoZero(a[i], n, 1), 0xAA, n);
        } else if (what == 14) {
            u64 *p = PushStruct(a[i], u64);
            wrong += *p != 0;
            *p = ~(u64)0;
        } else {
            u8 *p = what % 3 == 0 ? PushArray(a[i], u8, n) : what % 3 == 1 ? ArenaPush(a[i], n) : Str8Make(a[i], n).str;
            wrong += !all_are(p, n, 0);
            MemSet(p, 0xAA, n);
        }
    }
    Check(wrong == 0);
    for (u32 i = 0; i < MANY; i++)
        if (a[i])
            ArenaRelease(a[i]);
}

/* arenas go from thread to thread, and each is one thread's at a time */
internal void *arenas_of_a_thread(void *arg) {
    u32 state = (u32)(usize)arg;
    usize wrong = 0;
    u8 mine = (u8)(usize)arg;
    for (u32 i = 0; i < 3000; i++) {
        Arena *a = ArenaAlloc(junk_random(&state, 2) ? KB(4) : MB(1));
        usize n = 1 + junk_random(&state, 3000);
        u8 *p = PushArray(a, u8, n);
        wrong += !all_are(p, n, 0);
        MemSet(p, mine, n);
        ArenaTemp t = ScratchGet(0, 0);
        wrong += *PushStruct(t.arena, u64) != 0;
        ScratchRelease(t);
        wrong += !all_are(p, n, mine);
        ArenaRelease(a);
    }
    ScratchThreadFree();
    return (void *)wrong;
}

internal void arenas_in_threads(void) {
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

int main(void) {
    arenas_are_zeroed();
    arenas_in_threads();
    heap();
    Check(crashes(heap_past_end));
    Check(crashes(match_past_end));
    Check(!crashes(match_to_the_end));
    Check(crashes(more_paths_than_room));
    Check(!crashes(as_many_paths_as_room));
    Check(crashes(counted_after));
    Check(crashes(pair_grown_on_shared));
    Check(crashes(count_of_another));
    Check(crashes(grown_on_shared));
    Check(crashes(moved_past_end));
    Check(crashes(room_too_small));
    Check(crashes(load_past_end));
    Check(crashes(put_past_end));
    Check(crashes(run_past_end));
    test_once();
    test_bytes();
    test_arena();
    test_slice();
    test_string();

    Check(!crashes(in_range));
    Check(crashes(slice_past_end));
    Check(crashes(string_past_end));
    Check(crashes(count_wraps));
    Check(crashes(size_wraps));
    Check(crashes(arena_full));
    Check(crashes(buffer_too_small));
    Check(crashes(number_past_end));
    Check(crashes(array_of_other_size));
    Check(crashes(count_too_big));
    Check(crashes(scratch_conflicts));
#ifdef ASAN
    Check(crashes(bare_pointer_into_next));
    Check(crashes(after_release));
    Check(crashes(after_big_release));
#endif
    printf("%u checks, %u failed\n", g_run, g_failed);
    return g_failed != 0;
}
