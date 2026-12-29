/* Each line with a mistake says which: `expect: RULE`. Nothing else may be reported. */
#include "other.h"
#include <cbelt.h>
#include <cbelt_lib.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

Slice(U32Slice, u32);
//@ type U32Slice ('r : region)
//@ type U32Array ('r : region)
//@ type Mixed ('r : region)
//@ Mixed.v : u32 ptr 'r
//@ kind object = commit
typedef struct { u8 b[32]; } Hash; //@ type Hash ('k : object)
GrowingArray(U32Array, U32Slice, u32);
typedef struct { u32 other; u32 n; u32 *v COUNTED(n); } Mixed;

//@ takes_hash : Hash commit -> u32 ptr -> unit
void takes_hash(Hash h, u32 *p);
// next line, expect: signature
//@ wrong_count : u32 -> unit
void wrong_count(u32 a, u32 b);
// next line, expect: signature
//@ wrong_type : u32 -> u64
u32 wrong_type(u32 a);
// next line, expect: signature
//@ wrong_const : char ptr -> unit
void wrong_const(char const *s);
// next line, expect: signature
//@ wrong_syntax : u32 ->
void wrong_syntax(u32 a);
// next line, expect: signature
//@ nobody : u32 -> unit
// next line, expect: signature
//@     -> unit
//@ twice : u32 -> unit
void twice(u32 a);
// next line, expect: signature kind
//@ twice : u32 option -> unit
void twice(u32 a);
//@ over_lines : u32
//@     -> u64 const ptr
//@     -> ('a ptr -> unit)
//@     -> 'a ptr 's -> unit where 's != scratch
void over_lines(u32 a, u64 const *b, void (*f)(void *), void *c);
void unsigned_fn(u32 a);        // expect: no-signature

typedef u32 HandlerFn(u32 *p, u32 n);
HandlerFn by_typedef; // expect: no-signature

//@ takes_va : char const ptr -> va_list -> unit
void takes_va(char const *fmt, va_list args);

//@ indexing : Arena 'r ptr -> u32 ptr -> U32Slice 'r -> usize -> u32
u32 indexing(Arena *arena, u32 *p, U32Slice s, usize i) {
    u32 fixed[4] = { 0 };
    u32 x = p[i];              // expect: bare-index
    x += s.v[i];
    x += fixed[i];
    x += (u32) "abc"[i];
    x += i[p];                 // expect: bare-index
    u32 *q = s.v;
    x += q[i];                 // expect: bare-index
    x += *(p + i);             // expect: pointer-arithmetic
    p++;                       // expect: pointer-arithmetic
    p += 2;                    // expect: pointer-arithmetic
    x += (u32)(p - q);
    String8 str = Str8Lit("abc");
    x += str.str[i];
    U32Slice made = U32SliceMake(arena, 4);
    x += U32SliceSub(made, 1, 2).v[i];
    u32 *arr = PushArray(arena, u32, x);
    x += PushArray(arena, u32, p[i])[0]; // expect: bare-index bare-index
    return x + arr[0];         // expect: bare-index
}

typedef struct { u32 n; struct { u32 m; char const *deep; } in[2]; } Deep;
Slice(DeepSlice, Deep);
//@ type DeepSlice ('r : region)
//@ not_zeroed : Arena 'r ptr -> unit
void not_zeroed(Arena *arena) {
    U32SliceMakeNoZero(arena, 3);
    DeepSliceMakeNoZero(arena, 3); // expect: not-zeroed
    DeepSliceMake(arena, 3);
    u32 *numbers = PushArrayNoZero(arena, u32, 3);
    String8 *strings = PushArrayNoZero(arena, String8, 3); // expect: not-zeroed
    Unused(numbers); Unused(strings);
}

//@ calls : Arena 'r ptr -> unit
void calls(Arena *arena) {
    void *m = malloc(4);       // expect: banned-call
    void (*f)(void *) = free;  // expect: banned-call
    f(m);
    MemZero(m, 4);             // expect: banned-call
    Unused(MemMatch(m, m, 4)); // expect: banned-call
    unsigned_fn(1);            /* said above, once */
    puts("x");                 // expect: no-signature
    other_raw(0);              /* said in other.h */
    ArenaPushNoZero(arena, 4);       // expect: unsafe-call
    twice(1);
    u32 *p = m;                // expect: pointer-cast
    p = (u32 *)m;              // expect: pointer-cast
    p = (u32 *)(usize)4;       // expect: pointer-cast
    p = 0;
    p = NULL;
    p = (u32 *)0;
    u32 const *c = p;
    p = (u32 *)c;              // expect: pointer-cast
    m = p;
    goto end;                  // expect: goto
end:
    return;
}

//@ forging : U32Slice 'r ptr 'q -> u32 ptr 'r -> usize ptr 'q ptr -> unit
void forging(U32Slice *s, u32 *p, usize **out) {
    U32Slice zero = { 0 };
    U32Slice a = { .count = 9, .v = p }; // expect: forged-slice
    U32Slice b = { 9, p };     // expect: forged-slice
    s->count = 9;              // expect: forged-slice
    s->count++;                // expect: forged-slice
    s->v = p;                  // expect: forged-slice
    *out = &s->count;          // expect: forged-slice
    *s = zero;
    String8 str = Str8(p, 4);  // expect: forged-slice
    U32Array grown = { 0 };
    grown.cap = 99;            // expect: forged-slice
    Mixed mix = { .other = 1 };
    mix.other = 2;
    mix.n = 2;                 // expect: forged-slice
    u32 none = mix.n = 0;      // it holds nothing then
    mix.n = none = 0;
    mix.n = none = 1;          // expect: forged-slice
    s->count = 0;              // expect: forged-slice
    mix.v = 0;                 // expect: forged-slice
    mix = (Mixed){ .n = 3 };   // expect: forged-slice
    Unused(grown); Unused(mix);
    union { u32 a; f32 b; } u; // expect: union
    u.a = 1;
    Unused(a); Unused(b); Unused(str); Unused(u);
}

#define DEREF(p) ((p)[1])
#define CBELT_UNSAFE "for a while"
static u32 unsafe_too(u32 *p) { // expect: no-signature
    return p[3];
}
//@ unsafe raw_read : u32 ptr -> u32
static u32 raw_read(u32 *p) {
    return unsafe_too(p) + p[2];
}
//@ in_unsafe : u32 ptr -> u32
u32 in_unsafe(u32 *p) {
    return p[1] + DEREF(p);
}
#undef CBELT_UNSAFE
#if 0
#define CBELT_UNSAFE "never read"
#endif
/* #define CBELT_UNSAFE "in a comment" */

//@ after_unsafe : u32 ptr -> u32
u32 after_unsafe(u32 *p) {
    u32 x = DEREF(p);          // expect: bare-index
#define CBELT_UNSAFE "inside a function"
    x += p[2];
#undef CBELT_UNSAFE
    x += raw_read(p);          // expect: unsafe-call
    return x + p[3] + in_unsafe(p); // expect: bare-index
}
#define CBELT_UNSAFE                                                                        \
    "a reason so long that clang-format has put it on a line of its own, and it is one still"
//@ long_reason : u32 ptr -> u32
u32 long_reason(u32 *p) {
    return p[1];
}
#undef CBELT_UNSAFE
#define CBELT_UNSAFE // expect: unsafe-reason
