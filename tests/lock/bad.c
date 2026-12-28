/* locks: marked as in tests/lint/bad.c */
#include <cbelt.h>
#include <cbelt_short.h>

typedef struct { u32 lock; u32 free; u32 count; } Inner;
//@ Inner.count : u32 under lock
typedef struct { u32 lock; u32 total; Inner inner; u32 other; } Shared;
//@ Shared.total : u32 under lock
// next line, expect: kind
//@ Shared.other : u32 under no_such

//@ lock_it : locks u32 ptr -> unit
void lock_it(u32 *l);
//@ unlock_it : unlocks u32 ptr -> unit
void unlock_it(u32 *l);
//@ add : locked Shared ptr -> u32 -> unit
void add(Shared *s, u32 n) {
    s->total += n;
    s->inner.count++;
}
//@ begin : locks Shared ptr -> unit
void begin(Shared *s) {
    lock_it(&s->lock);
    s->total++;
}
//@ end : unlocks Shared ptr -> unit
void end(Shared *s) {
    s->total++;
    unlock_it(&s->lock);
}

//@ fine : Shared ptr -> b32 -> unit
void fine(Shared *s, b32 early) {
    lock_it(&s->lock);
    if (early) {
        unlock_it(&s->lock);
        return;
    }
    s->total++;
    add(s, 1);
    unlock_it(&s->lock);
    lock_it(&s->inner.lock);
    s->inner.count = s->inner.free;
    unlock_it(&s->inner.lock);
    begin(s);
    end(s);
    Shared mine = { 0 };
    mine.total = 1;
    Unused(mine);
}

//@ forgets : Shared ptr -> b32 -> unit
void forgets(Shared *s, b32 early) {
    s->total++;                           // expect: lock
    lock_it(&s->lock);
    if (early)
        return;                           // expect: lock
    s->inner.count++;                     // expect: lock
    unlock_it(&s->lock);
    s->total++;                           // expect: lock
    add(s, 1);                            // expect: lock
}

//@ twice : Shared ptr -> b32 -> unit
void twice(Shared *s, b32 yes) {
    lock_it(&s->lock);
    lock_it(&s->lock);                    // expect: lock
    unlock_it(&s->lock);
    unlock_it(&s->lock);                  // expect: lock
    if (yes)
        lock_it(&s->lock);
    s->total++;                           // expect: lock
    unlock_it(&s->lock);                  // expect: lock
    lock_it(&s->lock);
} // expect: lock

//@ loops : Shared ptr -> u32 -> unit
void loops(Shared *s, u32 n) {
    for (u32 i = 0; i < n; i++) {
        lock_it(&s->lock);
        if (s->total > i)
            break;
        unlock_it(&s->lock);
    }
    unlock_it(&s->lock);                  // expect: lock
    for (u32 i = 0; i < n; i++) {
        lock_it(&s->lock);                // expect: lock
        s->total++;
    }
} // expect: lock

//@ other_one : Shared ptr -> Shared ptr -> unit
void other_one(Shared *a, Shared *b) {
    lock_it(&a->lock);
    a->total = 1;
    b->total = 1;                         // expect: lock
    unlock_it(&b->lock);                  // expect: lock
    unlock_it(&a->lock);
}

//@ half : unlocks Shared ptr -> unit
void half(Shared *s) {
    lock_it(&s->lock);                    // expect: lock
    unlock_it(&s->lock);
    add(s, 1);                            // expect: lock
}

//@ says_so : locks Shared ptr -> unit
void says_so(Shared *s) {
    s->inner.free = 1;
} // expect: lock

//@ sometimes : locks Shared ptr -> b32 -> unit
void sometimes(Shared *s, b32 yes) {
    if (yes)
        lock_it(&s->lock);
} // expect: lock

//@ keeps : unlocks Shared ptr -> b32 -> unit
void keeps(Shared *s, b32 yes) {
    if (!yes)
        return;                           // expect: lock
    unlock_it(&s->lock);
}

//@ gives_away : locked Shared ptr -> unit
void gives_away(Shared *s) {
    unlock_it(&s->lock);
} // expect: lock

//@ lets_others : locked Shared ptr -> unit
void lets_others(Shared *s) {
    unlock_it(&s->lock);
    lock_it(&s->lock);
}

//@ one_way : Shared ptr -> b32 -> unit
void one_way(Shared *s, b32 yes) {
    if (yes)
        lock_it(&s->lock);
    s->total++;                           // expect: lock
    if (yes)
        unlock_it(&s->lock);              // expect: lock
} // expect: lock
