/* what is own is given up once on each way: `expect: RULE`, as in tests/lint/bad.c */
#include <cbelt.h>
#include <cbelt_lib.h>

//@ use : Arena 'r ptr -> b32
b32 use(Arena *arena);
//@ stop : char const ptr -> never
void stop(char const *why);
//@ borrow : ArenaTemp 'r -> unit
void borrow(ArenaTemp t);

//@ fine : b32 -> u32 -> b32
b32 fine(b32 early, u32 n) {
    ArenaTemp t = ScratchGet(0, 0);
    if (early) {
        ScratchRelease(t);
        return b_false;
    }
    if (n > 100)
        stop("too many");
    for (u32 i = 0; i < n; i++) {
        ArenaTemp in = ScratchGet(&t.arena, 1);
        if (i == 3) {
            ScratchRelease(in);
            continue;
        }
        if (use(in.arena)) {
            ScratchRelease(in);
            break;
        }
        ScratchRelease(in);
    }
    borrow(t);
    b32 ok = use(t.arena);
    ScratchRelease(t);
    return ok;
}

//@ forgotten : b32 -> unit
void forgotten(b32 early) {
    ArenaTemp t = ScratchGet(0, 0);
    if (early)
        return;                           // expect: own
    if (use(t.arena))
        stop("no matter");
    use(t.arena);
} // expect: own

//@ twice : b32 -> unit
void twice(b32 early) {
    ArenaTemp t = ScratchGet(0, 0);
    ScratchRelease(t);
    ScratchRelease(t);                    // expect: own
    ArenaTemp u = ScratchGet(0, 0);
    if (early)
        ScratchRelease(u);
    ScratchRelease(u);                    // expect: own
}

//@ after : b32 -> b32
b32 after(b32 early) {
    ArenaTemp t = ScratchGet(0, 0);
    if (early)
        ScratchRelease(t);
    use(t.arena);                         // expect: own
    if (!early)
        ScratchRelease(t);                // expect: own
    return use(t.arena);                  // expect: own own
}

//@ loops : u32 -> unit
void loops(u32 n) {
    for (u32 i = 0; i < n; i++) {
        ArenaTemp t = ScratchGet(0, 0);
        if (i == 2)
            continue;                     // expect: own
        if (i == 3)
            break;                        // expect: own
        use(t.arena);
    } // expect: own
    ArenaTemp once = ScratchGet(0, 0);
    while (n--)
        ScratchRelease(once);             // expect: own
    ArenaTemp again = ScratchGet(0, 0);
    for (;;) {
        if (use(again.arena))             // expect: own
            break;
        ScratchRelease(again);            // expect: own
    }
} // expect: own own

//@ endless : unit -> unit
void endless(void) {
    ArenaTemp t = ScratchGet(0, 0);
    for (;;) {
        if (use(t.arena)) {
            ScratchRelease(t);
            return;
        }
    }
}

//@ do_once : unit -> unit
void do_once(void) {
    ArenaTemp t = ScratchGet(0, 0);
    do {
        ScratchRelease(t);
    } while (0);
}

//@ switched : u32 -> unit
void switched(u32 n) {
    ArenaTemp t = ScratchGet(0, 0);
    switch (n) {
    case 1:
        ScratchRelease(t);
        return;
    case 2:
        use(t.arena);
        break;
    case 3:
        return;                           // expect: own
    default:
        break;
    }
    ScratchRelease(t);
}

//@ handed_on : unit -> own ArenaTemp 's
ArenaTemp handed_on(void) {
    ArenaTemp t = ScratchGet(0, 0);
    ArenaTemp moved = t;
    use(moved.arena);
    return moved;
}
//@ straight : unit -> own ArenaTemp 's
ArenaTemp straight(void) {
    return ScratchGet(0, 0);
}
//@ taken : own ArenaTemp 's -> b32 -> unit
void taken(ArenaTemp t, b32 early) {
    if (early)
        return;                           // expect: own
    ScratchRelease(t);
}
// next line, expect: kind
//@ not_given : unit -> ArenaTemp 's
ArenaTemp not_given(void) {
    ArenaTemp t = handed_on();
    return t;                             // expect: own region
}
//@ moved_away : unit -> unit
void moved_away(void) {
    ArenaTemp t = ScratchGet(0, 0);
    ArenaTemp u = t;
    use(t.arena);                         // expect: own
    taken(u, b_true);
    taken(ScratchGet(0, 0), b_false);
}

typedef struct { ArenaTemp kept; } Holder;
//@ type Holder ('r : region)
//@ Holder.kept : ArenaTemp 'r

//@ lost : Holder 'h ptr -> ArenaTemp 'r -> unit
void lost(Holder *h, ArenaTemp borrowed) {
    ScratchGet(0, 0);                     // expect: own
    use(ScratchGet(0, 0).arena);          // expect: own
    ScratchRelease(borrowed);             // expect: own
    ScratchRelease(h->kept);              // expect: own
    ArenaTemp t = ScratchGet(0, 0);
    t = ScratchGet(0, 0);                 // expect: own
    ScratchRelease(t);
    ArenaTemp k = ScratchGet(0, 0);
    h->kept = k;                          // expect: own region
#define CBELT_UNSAFE "given up somewhere else"
    ScratchRelease(k);
#undef CBELT_UNSAFE
    ArenaTemp late;
    if (use(0)) // expect: option
        late = ScratchGet(0, 0);
    ScratchRelease(late);                 // expect: own
}
