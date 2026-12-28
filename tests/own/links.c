/* A pointer that is there because something else isn't 0: a count, a flag, a second pointer.
 * And all that ends this. Marked as in tests/lint/bad.c */
#include <cbelt.h>
#include <cbelt_lib.h>
typedef struct {
    u32 count, first;
} Bytes;
//@ get : u32 -> Bytes ptr static option
Bytes *get(u32 at);
//@ use : Bytes const ptr -> u32
u32 use(Bytes const *b);
//@ set : u32 ptr -> unit
void set(u32 *n);
//@ next_to : Bytes const ptr -> Bytes ptr static
Bytes *next_to(Bytes const *b);
//@ maybe_next : Bytes const ptr -> Bytes ptr static option
Bytes *maybe_next(Bytes const *b);

//@ by_count : u32 -> u32
u32 by_count(u32 at) {
    Bytes *b = get(at);
    u32 n = b ? b->count : 0, sum = 0;
    for (u32 i = 0; i < n; i++)
        sum += use(b);
    if (n > 0)
        sum += b->first;
    if (!n)
        return sum;
    return sum + use(b);
}
//@ by_flag : u32 -> u32
u32 by_flag(u32 at) {
    Bytes *b = get(at);
    b32 ok = b != 0;
    b32 full = ok && b->count > 4;
    if (full)
        return use(b);
    return ok ? b->first : 0;
}
//@ by_second : u32 -> u32
u32 by_second(u32 at) {
    Bytes *b = get(at);
    Bytes *second = b ? maybe_next(b) : 0;
    Bytes *third = second ? maybe_next(second) : 0;
    return third ? use(third) + use(second) + use(b) : 0;
}
//@ both_ways : u32 -> u32
u32 both_ways(u32 at) {
    Bytes *b = get(at);
    Bytes *room = b ? next_to(b) : 0;
    Bytes *same = b;
    if (b)
        return use(room) + use(same);
    return use(room);                        // expect: option
}
//@ maybe_ways : u32 -> u32
u32 maybe_ways(u32 at) {
    Bytes *b = get(at);
    Bytes *second = b ? maybe_next(b) : 0;
    return b ? use(second) : 0;              // expect: option
}

/* ---- and here it is so no more ---- */

//@ other_pointer : u32 -> u32
u32 other_pointer(u32 at) {
    Bytes *b = get(at);
    u32 n = b ? b->count : 0;
    b = get(at + 1);
    return n ? use(b) : 0;                   // expect: option
}
//@ other_count : u32 -> u32
u32 other_count(u32 at) {
    Bytes *b = get(at);
    u32 n = b ? b->count : 0;
    n = at;
    return n ? use(b) : 0;                   // expect: option
}
//@ more_count : u32 -> u32
u32 more_count(u32 at) {
    Bytes *b = get(at);
    u32 n = b ? b->count : 0;
    n++;
    return n ? use(b) : 0;                   // expect: option
}
//@ added_count : u32 -> u32
u32 added_count(u32 at) {
    Bytes *b = get(at);
    u32 n = b ? b->count : 0;
    n += at;
    return n ? use(b) : 0;                   // expect: option
}
//@ by_address : u32 -> u32
u32 by_address(u32 at) {
    Bytes *b = get(at);
    u32 n = b ? b->count : 0;
    set(&n);
    return n ? use(b) : 0;                   // expect: option
}
//@ by_address_before : u32 -> u32
u32 by_address_before(u32 at) {
    Bytes *b = get(at);
    u32 n = 0, *way = &n;
    n = b ? b->count : 0;
    *way = 4;
    return n ? use(b) : 0;                   // expect: option
}
//@ on_one_way : u32 -> b32 -> u32
u32 on_one_way(u32 at, b32 yes) {
    Bytes *b = get(at);
    u32 n = at;
    if (yes)
        n = b ? b->count : 0;
    return n ? use(b) : 0;                   // expect: option
}
//@ in_a_loop : u32 -> u32
u32 in_a_loop(u32 at) {
    Bytes *b = get(at);
    u32 n = b ? b->count : 0, sum = 0;
    for (u32 i = 0; i < n; i++) {
        sum += use(b);                       // expect: option
        b = get(i);
    }
    return sum;
}
//@ wrong_way : u32 -> u32
u32 wrong_way(u32 at) {
    Bytes *b = get(at);
    u32 n = b ? 0 : 4;
    return n ? use(b) : 0;                   // expect: option
}
//@ either_of : u32 -> u32 -> u32
u32 either_of(u32 at, u32 other) {
    Bytes *b = get(at);
    u32 n = b ? b->count : other;
    u32 m = b || other;
    return (n ? use(b) : 0)                  // expect: option
           + (m ? b->first : 0);             // expect: option
}
//@ of_negative : u32 -> i32 -> u32
u32 of_negative(u32 at, i32 from) {
    Bytes *b = get(at);
    i32 n = b ? (i32)b->count : 0;
    if (from < n)
        return use(b);                       // expect: option
    return 0;
}
//@ moved : u32 -> u32
u32 moved(u32 at) {
    Bytes *b = get(at);
    Bytes *second = b;
#define CBELT_UNSAFE "a step, that is no more 0"
    second++;
#undef CBELT_UNSAFE
    return second ? use(b) : 0;              // expect: option
}
//@ each_time : u32 -> u32
u32 each_time(u32 at) {
    u32 sum = 0, n = 0;
    Bytes *b = 0;
    for (u32 i = 0; i < at; i++) {
        if (n)
            sum += use(b);                   // expect: option
        b = get(i);
        n = i;
    }
    return sum;
}
//@ kept_count : u32 -> u32
u32 kept_count(u32 at) {
    u32 sum = 0;
    for (u32 i = 0; i < at; i++) {
        Bytes *b = get(i);
        u32 n = b ? b->count : 0;
        while (n)
            sum += use(b), n = n ? n - 1 : 0;
    }
    return sum;
}
