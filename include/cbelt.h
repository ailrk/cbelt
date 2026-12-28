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
 * The `//@` lines are cbelt's types (docs/rules.md). A function without
 * one can't be called from safe code: the raw pushes, Str8C, Str8Range.
 *
 * Short names that may clash with other libraries (Min, Assert, internal)
 * are in cbelt_short.h.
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
//@ CbeltSetDieHook : CbeltDieHook ptr -> unit
void CbeltSetDieHook(CbeltDieHook *hook);
//@ CbeltDie : char const ptr -> unit
_Noreturn void CbeltDie(char const *msg);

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

typedef struct {
    u8 *base;
    usize pos;
    usize cap;
    usize peak; /* the most it held since memory was last given back */
} Arena;

typedef struct {
    Arena *arena;
    usize pos;
} ArenaTemp;

//@ ArenaAlloc : usize -> Arena 'r ptr
Arena *ArenaAlloc(usize cap);
//@ ArenaRelease : Arena 'r ptr -> unit
void ArenaRelease(Arena *arena);
void *ArenaPushAligned(Arena *arena, usize size, usize align); /* not zeroed; align: a power of two */
void *ArenaPush(Arena *arena, usize size);                     /* 8-aligned, not zeroed */
void *ArenaPushZero(Arena *arena, usize size);                 /* 8-aligned, zeroed */
/* no gap under ASan either: for an array or a string that grows in place on an arena of its own */
void *ArenaPushPacked(Arena *arena, usize size, usize align);
/* count elements; dies if the size doesn't fit. At least 8-aligned */
void *ArenaPushCount(Arena *arena, usize elem, usize count, usize align);
void *ArenaPushCountZero(Arena *arena, usize elem, usize count, usize align);
void ArenaPopTo(Arena *arena, usize pos);
//@ ArenaClear : Arena 'r ptr -> unit
void ArenaClear(Arena *arena);
//@ ArenaPos : Arena 'r ptr -> usize
usize ArenaPos(Arena *arena);

//@ ArenaTempBegin : Arena 'r ptr -> ArenaTemp 'r
ArenaTemp ArenaTempBegin(Arena *arena);
//@ ArenaTempEnd : ArenaTemp 'r -> unit
void ArenaTempEnd(ArenaTemp temp);

/* per-thread scratch arenas; pass the arenas you return results on as
 * `conflict`, so scratch is none of them */
//@ ScratchGet : Arena 'c ptr ptr -> u32 -> ArenaTemp 's
ArenaTemp ScratchGet(Arena **conflict, u32 count);
#define ScratchRelease(s) ArenaTempEnd(s)
//@ ScratchThreadFree : unit -> unit
void ScratchThreadFree(void); /* before a worker thread exits */

#define PushArray(a, T, n)       ((T *)ArenaPushCountZero((a), sizeof(T), (n), _Alignof(T)))
#define PushArrayNoZero(a, T, n) ((T *)ArenaPushCount((a), sizeof(T), (n), _Alignof(T)))
#define PushStruct(a, T)         PushArray(a, T, 1)

/* ---- slices ----
 *     CBELT_SLICE(HashSlice, Hash);
 *     HashSlice ids = HashSliceMake(arena, n);      // zeroed
 *     for (usize i = 0; i < ids.count; i++) ... ids.v[i] ...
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
    __attribute__((unused)) static inline Name Name##Sub(Name s, usize lo, usize hi) {                                 \
        hi = hi < s.count ? hi : s.count;                                                                              \
        lo = lo < hi ? lo : hi;                                                                                        \
        return (Name){ .count = hi - lo, .v = s.v ? s.v + lo : s.v };                                                  \
    }                                                                                                                  \
    _Static_assert(1, "")

/* ---- arrays that grow ----
 *     CBELT_ARRAY(HashArray, HashSlice, Hash);      // after its slice
 *     HashArray a = { 0 };
 *     HashArrayPush(arena, &a, h);                  // a.v[i] as in a slice
 *     HashSlice s = HashArrayView(a);               // what it holds now
 * Growing copies to a place twice as big; a view from before still shows the
 * old place. */
#define CBELT_ARRAY(Name, Slice, T)                                                                                    \
    typedef struct {                                                                                                   \
        usize count, cap;                                                                                              \
        T *v COUNTED(count);                                                                                           \
    } Name;                                                                                                            \
    __attribute__((unused)) static inline void Name##Push(Arena *arena, Name *a, T x) {                                \
        if (a->count == a->cap) {                                                                                      \
            usize cap = a->cap ? a->cap * 2 : 16;                                                                      \
            T *v = PushArrayNoZero(arena, T, cap);                                                                     \
            if (a->count)                                                                                              \
                __builtin_memcpy(v, a->v, a->count * sizeof(T));                                                       \
            a->v = v;                                                                                                  \
            a->cap = cap;                                                                                              \
        }                                                                                                              \
        a->count++;                                                                                                    \
        a->v[a->count - 1] = x;                                                                                        \
    }                                                                                                                  \
    __attribute__((unused)) static inline Slice Name##View(Name a) {                                                   \
        return (Slice){ .count = a.count, .v = a.v };                                                                  \
    }                                                                                                                  \
    _Static_assert(1, "")

/* ---- strings ---- */

typedef struct {
    usize size;
    u8 *str COUNTED(size);
} String8;

typedef struct String8Node String8Node;
struct String8Node {
    String8Node *next;
    String8 string;
};

typedef struct {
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
//@ Str8Prefix : String8 'a -> usize -> String8 'a
String8 Str8Prefix(String8 s, usize n);
//@ Str8Suffix : String8 'a -> usize -> String8 'a
String8 Str8Suffix(String8 s, usize n);
//@ Str8Skip : String8 'a -> usize -> String8 'a
String8 Str8Skip(String8 s, usize n);
//@ Str8Chop : String8 'a -> usize -> String8 'a
String8 Str8Chop(String8 s, usize n);
//@ Str8Substr : String8 'a -> usize -> usize -> String8 'a
String8 Str8Substr(String8 s, usize lo, usize hi);
//@ Str8Trim : String8 'a -> String8 'a
String8 Str8Trim(String8 s);

/* searching, comparing */
//@ Str8FindByte : String8 'a -> u8 -> usize
usize Str8FindByte(String8 s, u8 byte);
//@ Str8FindByteRev : String8 'a -> u8 -> usize
usize Str8FindByteRev(String8 s, u8 byte);
//@ Str8FindSubstr : String8 'a -> String8 'b -> usize
usize Str8FindSubstr(String8 hay, String8 needle);
//@ Str8Match : String8 'a -> String8 'b -> b32
b32 Str8Match(String8 a, String8 b);
//@ Str8HasPrefix : String8 'a -> String8 'b -> b32
b32 Str8HasPrefix(String8 s, String8 prefix);
//@ Str8Cmp : String8 'a -> String8 'b -> i32
i32 Str8Cmp(String8 a, String8 b); /* bytewise, shorter first on tie */
//@ Str8Hash : String8 'a -> u64
u64 Str8Hash(String8 s); /* for tables in memory only: not the same on every machine */

/* pops up to (not including) `sep` from *s, and the sep */
//@ Str8Eat : String8 'a ptr -> u8 -> String8 'a
String8 Str8Eat(String8 *s, u8 sep);

/* building. What is made has a NUL after it, not counted */
//@ Str8ListPush : Arena 'r ptr -> String8List 'r ptr -> String8 'r -> unit
void Str8ListPush(Arena *arena, String8List *list, String8 str);
//@ Str8ListPushF : Arena 'r ptr -> String8List 'r ptr -> char const ptr -> ... -> unit
void Str8ListPushF(Arena *arena, String8List *list, char const *fmt, ...) __attribute__((format(printf, 3, 4)));
//@ Str8ListJoin : Arena 'r ptr -> String8List 'a ptr -> String8 'b -> String8 'r
String8 Str8ListJoin(Arena *arena, String8List *list, String8 sep);
//@ Str8Cat2 : Arena 'r ptr -> String8 'a -> String8 'b -> String8 'r
String8 Str8Cat2(Arena *arena, String8 a, String8 b);
//@ Str8Cat3 : Arena 'r ptr -> String8 'a -> String8 'b -> String8 'c -> String8 'r
String8 Str8Cat3(Arena *arena, String8 a, String8 b, String8 c);
//@ Str8Copy : Arena 'r ptr -> String8 'a -> String8 'r
String8 Str8Copy(Arena *arena, String8 s);
//@ Str8F : Arena 'r ptr -> char const ptr -> ... -> String8 'r
String8 Str8F(Arena *arena, char const *fmt, ...) __attribute__((format(printf, 2, 3)));
//@ Str8CStr : Arena 'r ptr -> String8 'a -> char ptr
char *Str8CStr(Arena *arena, String8 s);

/* paths, always with '/' */
//@ Str8PathJoin : Arena 'r ptr -> String8 'a -> String8 'b -> String8 'r
String8 Str8PathJoin(Arena *arena, String8 a, String8 b);
//@ Str8PathDir : String8 'a -> String8 'a
String8 Str8PathDir(String8 path); /* "" if no slash */
//@ Str8PathBase : String8 'a -> String8 'a
String8 Str8PathBase(String8 path); /* what follows the last slash; all of it if none */

/* numbers: read up to the first byte that is no digit; too big wraps */
//@ Str8ToU64 : String8 'a -> u32 -> u64
u64 Str8ToU64(String8 s, u32 base);
//@ Str8ToI64 : String8 'a -> i64
i64 Str8ToI64(String8 s);
//@ Str8IsHex : String8 'a -> b32
b32 Str8IsHex(String8 s); /* lowercase, not empty */

#endif /* CBELT_H */
