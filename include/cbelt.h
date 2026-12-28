#ifndef CBELT_H
#define CBELT_H

/*
 * cbelt: the base library of a safer dialect of plain C.
 *
 * Any C11 compiler with the GNU extensions builds it (gcc, clang). A file
 * that includes this header itself is held to docs/rules.md by cbelt's
 * tools; without them this is an ordinary library.
 *
 *   types     u8 ... f64, usize, b32
 *   slices    CBELT_SLICE: a pointer that knows its count
 *   arrays    CBELT_ARRAY: a slice that grows, on an arena
 *   arenas    all memory; scoped scratch for what is temporary
 *   strings   String8: bytes with their length, never NUL-terminated
 *
 * How things are named:
 *   Make      something of a given size, zeroed; Push puts one more into what is there
 *   NoZero    old contents are in it. Without the word it is zeroed
 *   Release   gives up an arena, or what has one; Free is only for HeapNew
 *   Of        looks at what is there already, and copies nothing
 *   PushArray, PushStruct, ArenaPush: onto the arena they are given
 *
 * The signatures are in cbelt.cbelt (docs/rules.md). What is unsafe there
 * can't be called from safe code: the raw pushes, Str8C, Str8Range.
 *
 * Short names that may clash with other libraries (Min, Assert, internal)
 * are in cbelt_lib.h.
 */

#include <stddef.h>
#include <stdint.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t i8;
typedef int16_t i16;
typedef int32_t i32;
typedef int64_t i64;
typedef float f32;
typedef double f64;
typedef u64 usize;
typedef i64 isize;
typedef i32 b32;

/* COUNTED(n): the pointer has n elements, n being a field of the same
 * struct, declared before it (clang wants that order). With
 * -fsanitize=bounds, indexing the field past n traps. Nothing where the
 * compiler doesn't know it. */
#ifdef __has_attribute
#if __has_attribute(counted_by)
#define COUNTED(n) __attribute__((counted_by(n)))
#endif
#endif
#ifndef COUNTED
#define COUNTED(n)
#endif

/* Ends the program with a message. The hook, if set, is called first: it
 * may clean up, or leave by itself (exit, longjmp). */
typedef void CbeltDieHook(char const *msg);
void CbeltSetDieHook(CbeltDieHook *hook);
_Noreturn void CbeltDie(char const *msg);

#if defined(__SANITIZE_ADDRESS__)
#define CBELT_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define CBELT_ASAN 1
#endif
#endif

/* ---- arenas ----
 * A linear allocator over one big reservation of address space. The system
 * backs only the pages that are touched, so reserve generously. Lifetimes
 * are which arena you push onto, and scratch scopes:
 *
 *     ArenaTemp t = ScratchGet(&out, 1);   // scratch that isn't `out`
 *     ... push freely onto t.arena ...
 *     ScratchRelease(t);                   // everything since is gone
 *
 * Under AddressSanitizer, memory not pushed is poisoned and there is a gap
 * after each push, so running from one object into the next is caught. */

typedef struct Arena {
    u8 *base;
    usize pos;
    usize cap;
    usize peak;   /* what lies above it, and above pos, was never written to: it is zero */
    usize mapped; /* bytes from the system; 0: it is a small one, from malloc */
} Arena;

typedef struct ArenaTemp {
    Arena *arena;
    usize pos;
} ArenaTemp;

/* Cheap enough for one small tree: up to 64 KB it is one malloc, and a bigger one that
 * was released is used again. */
Arena *ArenaAlloc(usize cap);   /* whoever has it releases it, or gives it to something that does */
Arena *ArenaForever(usize cap); /* the same, never to be released: what is in it lasts as long as the program */
void ArenaRelease(Arena *arena);
void *ArenaPushAlignedNoZero(Arena *arena, usize size, usize align); /* not zeroed; align: a power of two */
void *ArenaPushNoZero(Arena *arena, usize size);                     /* 8-aligned, not zeroed */
void *ArenaPush(Arena *arena, usize size);                           /* 8-aligned, zeroed */
/* no gap under ASan either: for an array or a string that grows in place on an arena of its own */
void *ArenaPushPackedNoZero(Arena *arena, usize size, usize align);
void *CbeltPushSlow(Arena *arena, usize elem, usize count, usize align);
void CbeltZeroUsed(Arena *arena, void *mem, usize size);
/* count elements; dies if the size doesn't fit. At least 8-aligned */
__attribute__((unused)) static inline void *ArenaPushCountNoZero(Arena *arena, usize elem, usize count, usize align) {
#ifndef CBELT_ASAN
    usize size, to = align < 8 ? 8 : align;
    usize start = (arena->pos + to - 1) & ~(to - 1);
    /* the base is aligned to 16 */
    if (__builtin_expect(to <= 16 && !__builtin_mul_overflow(elem, count, &size) && start <= arena->cap &&
                             size <= arena->cap - start,
                         1)) {
        arena->pos = start + size;
        return arena->base + start;
    }
#endif
    return CbeltPushSlow(arena, elem, count, align);
}
__attribute__((unused)) static inline void *ArenaPushCount(Arena *arena, usize elem, usize count, usize align) {
    void *mem = ArenaPushCountNoZero(arena, elem, count, align);
    usize size = elem * count; /* it fits: ArenaPushCountNoZero looked */
    if (__builtin_constant_p(size) && size <= 256)
        __builtin_memset(mem, 0, size);
    else
        CbeltZeroUsed(arena, mem, size);
    return mem;
}
void ArenaPopTo(Arena *arena, usize pos);
void ArenaClear(Arena *arena);
usize ArenaPos(Arena *arena);

ArenaTemp ArenaTempBegin(Arena *arena);
void ArenaTempEnd(ArenaTemp temp);

/* per-thread scratch arenas; pass the arenas you return results on as
 * `conflict`, so scratch is none of them */
ArenaTemp ScratchGet(Arena **conflict, u32 count);
#define ScratchRelease(s) ArenaTempEnd(s)
void ScratchThreadFree(void); /* before a worker thread exits */

#define PushArray(a, T, n)       ((T *)ArenaPushCount((a), sizeof(T), (n), _Alignof(T)))
#define PushArrayNoZero(a, T, n) ((T *)ArenaPushCountNoZero((a), sizeof(T), (n), _Alignof(T)))
#define PushStruct(a, T)         PushArray(a, T, 1)

/* ---- slices ----
 *     CBELT_SLICE(HashSlice, Hash);
 *     HashSlice ids = HashSliceMake(arena, n);      // zeroed
 *     for (usize i = 0; i < ids.count; i++) ... ids.v[i] ...
 *     HashSlice mine = HashSliceCopy(arena, ids);
 *     HashSliceMove(ids, 1, 0, n - 1);             // memmove, by elements
 *     HashSliceSort(ids, by_bytes);                 // CbeltOrder
 *     HashSlice some = HashSliceSub(ids, lo, hi);   // [lo, hi), cut to what there is
 * Index through the slice: `Hash *p = ids.v; p[i]` is not checked. */
#define CBELT_SLICE(Name, T)                                                                                           \
    typedef struct {                                                                                                   \
        usize count;                                                                                                   \
        T *v COUNTED(count);                                                                                           \
    } Name;                                                                                                            \
    __attribute__((unused)) static inline Name Name##Make(Arena *arena, usize count) {                                 \
        return (Name){ .count = count, .v = PushArray(arena, T, count) };                                              \
    }                                                                                                                  \
    /* with what was there before in it: for numbers, not for what points somewhere */                                 \
    __attribute__((unused)) static inline Name Name##MakeNoZero(Arena *arena, usize count) {                           \
        return (Name){ .count = count, .v = PushArrayNoZero(arena, T, count) };                                        \
    }                                                                                                                  \
    __attribute__((unused)) static inline Name Name##Sub(Name s, usize lo, usize hi) {                                 \
        hi = hi < s.count ? hi : s.count;                                                                              \
        lo = lo < hi ? lo : hi;                                                                                        \
        return (Name){ .count = hi - lo, .v = s.v ? s.v + lo : s.v };                                                  \
    }                                                                                                                  \
    __attribute__((unused)) static inline Name Name##Copy(Arena *arena, Name s) {                                      \
        Name to = { .count = s.count, .v = PushArrayNoZero(arena, T, s.count) };                                       \
        if (s.count)                                                                                                   \
            __builtin_memcpy(to.v, s.v, s.count * sizeof(T));                                                          \
        return to;                                                                                                     \
    }                                                                                                                  \
    /* n elements from `from` on go to `to` on; they may overlap */                                                    \
    __attribute__((unused)) static inline void Name##Move(Name s, usize to, usize from, usize n) {                     \
        if (n > s.count || to > s.count - n || from > s.count - n)                                                     \
            CbeltDie("elements moved past the end");                                                                   \
        if (n)                                                                                                         \
            __builtin_memmove(s.v + to, s.v + from, n * sizeof(T));                                                    \
    }                                                                                                                  \
    __attribute__((unused)) static inline void Name##Sort(Name s, CbeltOrder *order) {                                 \
        CbeltSort(s.v, s.count, sizeof(T), order);                                                                     \
    }                                                                                                                  \
    _Static_assert(1, "")

/* A counted pair in a struct of your own, set together: count elements, zeroed.
 *     struct { u32 chunk_count; ChunkRef *chunks COUNTED(chunk_count); ... } m;
 *     MakeCounted(arena, m.chunks, m.chunk_count, n);
 * and from a slice, which it then shares: */
#define MakeCounted(a, pointer, count_field, n)                                                                        \
    do {                                                                                                               \
        usize cbelt_count = (n);                                                                                       \
        __typeof__(pointer) cbelt_new = (__typeof__(pointer))ArenaPushCount((a), sizeof(*(pointer)), cbelt_count,      \
                                                                            _Alignof(__typeof__(*(pointer))));         \
        if (!CbeltIsPair(pointer, count_field))                                                                        \
            CbeltDie("this is not the count of that pointer");                                                         \
        (count_field) = CbeltFits(cbelt_count, (__typeof__(count_field))cbelt_count);                                  \
        (pointer) = cbelt_new;                                                                                         \
    } while (0)
#define SetCounted(pointer, count_field, slice)                                                                        \
    do {                                                                                                               \
        __typeof__(slice) cbelt_slice = (slice);                                                                       \
        if (!CbeltIsPair(pointer, count_field))                                                                        \
            CbeltDie("this is not the count of that pointer");                                                         \
        (count_field) = CbeltFits(cbelt_slice.count, (__typeof__(count_field))cbelt_slice.count);                      \
        (pointer) = cbelt_slice.v;                                                                                     \
    } while (0)
/* One more in a counted pair, zeroed: it is the last, pointer[count_field - 1]. None
 * ever moves, so pointers to them stay good. For that the arena is the pair's alone.
 *     PushCountedInPlace(ix->node_arena, ix->nodes, ix->node_count); */
#define PushCountedInPlace(only, pointer, count_field)                                                                 \
    do {                                                                                                               \
        if (!CbeltIsPair(pointer, count_field))                                                                        \
            CbeltDie("this is not the count of that pointer");                                                         \
        __typeof__(pointer) cbelt_all =                                                                                \
            (__typeof__(pointer))CbeltGrow((only), (pointer), (count_field), sizeof(*(pointer)));                      \
        (count_field) = CbeltFits((usize)(count_field) + 1, (__typeof__(count_field))((count_field) + 1));             \
        (pointer) = cbelt_all;                                                                                         \
    } while (0)
/* the first n of a counted pair stay; if there are fewer, all do */
#define CutCounted(pointer, count_field, n)                                                                            \
    do {                                                                                                               \
        usize cbelt_count = (n);                                                                                       \
        if (!CbeltIsPair(pointer, count_field))                                                                        \
            CbeltDie("this is not the count of that pointer");                                                         \
        if (cbelt_count < (count_field))                                                                               \
            (count_field) = (__typeof__(count_field))cbelt_count;                                                      \
    } while (0)
/* is count_field the one that COUNTED names for the pointer? The compiler knows,
 * and there is nothing left of the question when it is optimized. An older clang
 * (21) knows it only of arrays at a struct's end: there it isn't asked */
#ifdef __has_builtin
#if __has_builtin(__builtin_counted_by_ref) && (!defined(__clang__) || __clang_major__ >= 23)
#define CbeltIsPair(pointer, count_field) ((void *)__builtin_counted_by_ref(pointer) == (void *)&(count_field))
#endif
#endif
#ifndef CbeltIsPair
#define CbeltIsPair(pointer, count_field) 1
#endif
/* room for one more behind the `count` there are, where they are: they begin the arena */
void *CbeltGrow(Arena *only, void *v, usize count, usize size);
/* a u32 count_field can't hold every usize */
usize CbeltFits(usize count, usize as_field);

/* sorts the slice in place, by order(&a, &b): < 0, 0 or > 0. Its parameters are
 * void const * to C, and T const ptr to cbelt */
typedef int CbeltOrder(void const *a, void const *b);
void CbeltSort(void *v, usize count, usize size, CbeltOrder *order);

/* a fixed array as a slice: U32Slice s = SliceOf(U32Slice, counts); */
#define SliceOf(Name, a) ((Name){ .count = sizeof(a) / sizeof((a)[0]) + CbeltIsArray(a), .v = (a) })

/* ---- arrays that grow ----
 *     CBELT_ARRAY(HashArray, HashSlice, Hash);      // after its slice
 *     HashArray a = { 0 };
 *     HashArrayPush(arena, &a, h);                  // a.v[i] as in a slice
 *     Hash *h = HashArrayPushInPlace(own_arena, &a); // instead of Push: in place, h stays good
 *     HashArrayCut(&a, 1);                          // the first one stays
 *     HashSlice s = HashArrayView(a);               // what it holds now
 * Growing copies to a place twice as big; a view from before still shows the
 * old place. */
#define CBELT_ARRAY(Name, Slice, T)                                                                                       \
    typedef struct {                                                                                                      \
        usize count, cap;                                                                                                 \
        T *v COUNTED(count);                                                                                              \
    } Name;                                                                                                               \
    __attribute__((unused)) static inline void Name##Push(Arena *arena, Name *a, T x) {                                   \
        if (a->count == a->cap) {                                                                                         \
            usize cap = a->cap ? a->cap * 2 : 16;                                                                         \
            T *v = PushArrayNoZero(arena, T, cap);                                                                        \
            if (a->count)                                                                                                 \
                __builtin_memcpy(v, a->v, a->count * sizeof(T));                                                          \
            a->v = v;                                                                                                     \
            a->cap = cap;                                                                                                 \
        }                                                                                                                 \
        a->count++;                                                                                                       \
        a->v[a->count - 1] = x;                                                                                           \
    }                                                                                                                     \
    /* One more, zeroed, and none ever moves: pointers to them stay good. For                                           \
     * this the arena must be the array's alone, or the program ends */ \
    __attribute__((unused)) static inline T *Name##PushInPlace(Arena *only, Name *a) {                                    \
        T *next = (T *)ArenaPushPackedNoZero(only, sizeof(T), _Alignof(T));                                               \
        if (a->count && next != a->v + a->count)                                                                          \
            CbeltDie("an array that grows in place shares its arena");                                                    \
        if (!a->count)                                                                                                    \
            a->v = next;                                                                                                  \
        a->count++;                                                                                                       \
        a->cap = a->count;                                                                                                \
        __builtin_memset(next, 0, sizeof(T));                                                                             \
        return next;                                                                                                      \
    }                                                                                                                     \
    /* the first count stay, and the room for the rest */                                                                 \
    __attribute__((unused)) static inline void Name##Cut(Name *a, usize count) {                                          \
        if (count < a->count)                                                                                             \
            a->count = count;                                                                                             \
    }                                                                                                                     \
    __attribute__((unused)) static inline Slice Name##View(Name a) {                                                      \
        return (Slice){ .count = a.count, .v = a.v };                                                                     \
    }                                                                                                                     \
    _Static_assert(1, "")

/* ---- the heap ----
 * For what ends by itself, and not with an arena. Each thing has one owner: a
 * variable, or a field that is `own`.
 *     Node *n = HeapNew(Node);                      // zeroed
 *     HeapFree(n);
 * and arrays that grow, and move when they do:
 *     CBELT_HEAP_ARRAY(Ints, IntSlice, i32);        // after its slice
 *     Ints a = { 0 };
 *     IntsPush(&a, 5);                              // pointers into it are no good after this
 *     IntsCut(&a, 1);
 *     IntSlice s = IntsView(a);
 *     IntsRelease(&a);                              // a is empty then, and can be used again
 * With ArenaAlloc and CBELT_ARRAY's PushInPlace an array never moves. */
#define HeapNew(T) ((T *)CbeltHeapNew(sizeof(T)))
void *CbeltHeapNew(usize size);
void HeapFree(void *p); /* 0 is fine */
void *CbeltHeapGrow(void *v, usize elem, usize *cap);
#define CBELT_HEAP_ARRAY(Name, Slice, T)                                                                               \
    typedef struct {                                                                                                   \
        usize count, cap;                                                                                              \
        T *v COUNTED(count);                                                                                           \
    } Name;                                                                                                            \
    __attribute__((unused)) static inline void Name##Push(Name *a, T x) {                                              \
        if (a->count == a->cap)                                                                                        \
            a->v = (T *)CbeltHeapGrow(a->v, sizeof(T), &a->cap);                                                       \
        a->count++;                                                                                                    \
        a->v[a->count - 1] = x;                                                                                        \
    }                                                                                                                  \
    __attribute__((unused)) static inline void Name##Cut(Name *a, usize count) {                                       \
        if (count < a->count)                                                                                          \
            a->count = count;                                                                                          \
    }                                                                                                                  \
    __attribute__((unused)) static inline void Name##Release(Name *a) {                                                \
        HeapFree(a->v);                                                                                                \
        *a = (Name){ 0 };                                                                                              \
    }                                                                                                                  \
    __attribute__((unused)) static inline Slice Name##View(Name a) {                                                   \
        return (Slice){ .count = a.count, .v = a.v };                                                                  \
    }                                                                                                                  \
    _Static_assert(1, "")

/* ---- strings ---- */

typedef struct String8 {
    usize size;
    u8 *str COUNTED(size);
} String8;

typedef struct String8Node String8Node;
struct String8Node {
    String8Node *next;
    String8 string;
};

typedef struct String8List {
    String8Node *first;
    String8Node *last;
    usize node_count;
    usize total_size;
} String8List;

#define Str8(p, n)     ((String8){ .size = (usize)(n), .str = (u8 *)(p) })
#define Str8Lit(s)     ((String8){ .size = sizeof("" s) - 1, .str = (u8 *)(s) })
#define Str8Expand(s)  (int)(s).size, (char *)(s).str /* for %.*s */
#define STR8_NOT_FOUND (~(usize)0)

String8 Str8C(char const *cstr);
String8 Str8Range(u8 *first, u8 *opl);

/* slicing: always cut to what there is */
String8 Str8Prefix(String8 s, usize n);
String8 Str8Suffix(String8 s, usize n);
String8 Str8Skip(String8 s, usize n);
String8 Str8Chop(String8 s, usize n);
String8 Str8Substr(String8 s, usize lo, usize hi);
String8 Str8Trim(String8 s);

/* searching, comparing */
usize Str8FindByte(String8 s, u8 byte);
usize Str8FindByteRev(String8 s, u8 byte);
usize Str8FindSubstr(String8 hay, String8 needle);
b32 Str8Match(String8 a, String8 b);
b32 Str8HasPrefix(String8 s, String8 prefix);
i32 Str8Cmp(String8 a, String8 b); /* bytewise, shorter first on tie */
u64 Str8Hash(String8 s);           /* for tables in memory only: not the same on every machine */

/* pops up to (not including) `sep` from *s, and the sep */
String8 Str8Eat(String8 *s, u8 sep);

/* building. What is made has a NUL after it, not counted */
void Str8ListPush(Arena *arena, String8List *list, String8 str);
void Str8ListPushF(Arena *arena, String8List *list, char const *fmt, ...) __attribute__((format(printf, 3, 4)));
String8 Str8ListJoin(Arena *arena, String8List *list, String8 sep);
String8 Str8Cat2(Arena *arena, String8 a, String8 b);
String8 Str8Cat3(Arena *arena, String8 a, String8 b, String8 c);
String8 Str8Copy(Arena *arena, String8 s);
String8 Str8F(Arena *arena, char const *fmt, ...) __attribute__((format(printf, 2, 3)));
char *Str8CStr(Arena *arena, String8 s);

/* paths, always with '/' */
String8 Str8PathJoin(Arena *arena, String8 a, String8 b);
String8 Str8PathDir(String8 path);  /* "" if no slash */
String8 Str8PathBase(String8 path); /* what follows the last slash; all of it if none */

/* bytes to be filled in: s.str[i] = ... ; */
String8 Str8Make(Arena *arena, usize size);
String8 Str8MakeNoZero(Arena *arena, usize size);
/* a fixed array as bytes, u8 b[32] say; what isn't an array doesn't compile */
#define Str8Of(a) ((String8){ .size = sizeof(a) + CbeltIsArray(a), .str = (u8 *)(a) })
/* the other way: s has just as many bytes as the array, or the program ends */
#define Str8Into(a, s) CbeltCopyInto((a), sizeof(a) + CbeltIsArray(a), (s))
#define CbeltIsArray(a)                                                                                                \
    (0 *                                                                                                               \
     sizeof(struct { int not_an_array : __builtin_types_compatible_p(__typeof__(a), __typeof__(&(a)[0])) ? -1 : 1; }))
void CbeltCopyInto(void *array, usize size, String8 s);

/* four bytes at `at` as they lie, for hashing and comparing: on another machine
 * it may be another number */
static inline u32 Str8Load32(String8 s, usize at) {
    if (__builtin_expect(at > s.size || s.size - at < 4, 0))
        CbeltDie("four bytes read past the end");
    u32 v;
    __builtin_memcpy(&v, s.str + at, 4);
    return v;
}
/* `from`, written over what is in `to` from `at` on */
void Str8Put(String8 to, usize at, String8 from);
/* n bytes of the same text from `from` to `at`, first to last: if they overlap, a
 * run of what is between them comes of it, as in LZ */
void Str8Run(String8 s, usize at, usize from, usize n);

/* the first n bytes, taken off *s; fewer if there are no more */
String8 Str8EatBytes(String8 *s, usize n);
/* a little-endian number of n bytes, taken off *s. That there are as many is for
 * who calls to see to: the program ends if not */
u64 Str8EatLE(String8 *s, u32 n);

/* numbers: read up to the first byte that is no digit; too big wraps */
u64 Str8ToU64(String8 s, u32 base);
i64 Str8ToI64(String8 s);
b32 Str8IsHex(String8 s); /* lowercase, not empty */

/* ---- writing into a buffer whose size is known ----
 *     Buf b = BufMake(arena, 40);
 *     BufStr(&b, name);
 *     BufByte(&b, ' ');
 *     BufU64(&b, size);
 *     String8 line = BufDone(&b);     // what was written
 * More than there is room for ends the program. */
typedef struct Buf {
    usize cap;
    u8 *v COUNTED(cap);
    usize at;
} Buf;

Buf BufMake(Arena *arena, usize cap);
Buf BufOn(String8 room); /* over bytes there are: u8 b[24]; BufOn(Str8Of(b)) */
void BufStr(Buf *b, String8 s);
void BufByte(Buf *b, u8 byte);
void BufU64(Buf *b, u64 n);          /* in decimal */
void BufLE(Buf *b, u64 n, u32 size); /* little-endian, in size bytes */
void BufHex(Buf *b, String8 bytes);  /* two digits a byte, lowercase */
String8 BufDone(Buf *b);

/* ---- room that is used again ----
 * For one thing after another, each of another size: a message, a file.
 *     Room room = { 0 };
 *     String8 bytes = RoomFor(&room, GB(1), n);     // n bytes, not zeroed
 * What was there before is written over, but stays memory: an old view of it
 * shows something new, and nothing worse. `most` is the biggest n there will be;
 * it is reserved, and only what is used is backed. */
typedef struct Room {
    Arena *arena;
} Room;

String8 RoomFor(Room *room, usize most, usize n);
void RoomRelease(Room *room);

#endif /* CBELT_H */
