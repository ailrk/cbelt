/* arenas that end, alone and in structs: marked as in tests/lint/bad.c */
#include <cbelt.h>
#include <cbelt_lib.h>
//@ look : String8 'a -> unit
void look(String8 s);
//@ fine : unit -> unit
void fine(void) {
    Arena *a = ArenaAlloc(MB(1));
    look(Str8F(a, "x"));
    ArenaRelease(a);
}
//@ leaks : b32 -> unit
void leaks(b32 early) {
    Arena *a = ArenaAlloc(MB(1));
    if (early)
        return;                           // expect: own
    ArenaRelease(a);
}
//@ after : unit -> unit
void after(void) {
    Arena *a = ArenaAlloc(MB(1));
    String8 s = Str8F(a, "x");
    ArenaRelease(a);
    look(s);                              // expect: region
}
typedef struct { Arena *arena; } Out;
//@ type Out ('r : region)
//@ Out.arena : own Arena 'r ptr 'r
//@ OutMake : unit -> own Out 's
Out OutMake(void) {
    Out o = { .arena = ArenaAlloc(MB(1)) };
    return o;
}
//@ out_end : own Out 'r -> unit
void out_end(Out o) { ArenaRelease(o.arena); }
//@ uses_out : b32 -> unit
void uses_out(b32 early) {
    Out o = OutMake();
    if (early)
        return;                           // expect: own
    out_end(o);
}
//@ direct : unit -> unit
void direct(void) {
    Out o = OutMake();
    ArenaRelease(o.arena);
}
typedef struct { Arena *kept; } Remote;
//@ type Remote ('r : region)
//@ Remote.kept : own Arena 'r ptr 'r option
//@ start : Remote 'r ptr -> unit
void start(Remote *r) { r->kept = ArenaAlloc(MB(1)); } // expect: own
//@ stop : clears Remote 'r ptr -> unit
void stop(Remote *r) { ArenaRelease(r->kept); } // expect: own own option

//@ again : clears Remote 'r ptr -> unit
void again(Remote *r) {
    if (r->kept)
        ArenaRelease(r->kept);
    r->kept = ArenaAlloc(MB(1));
}
//@ text_of : Remote 'r ptr -> String8 'r
String8 text_of(Remote *r);
//@ bug2 : clears Remote 'r ptr -> unit
void bug2(Remote *r) {
    String8 t = text_of(r);
    again(r);
    look(t);                              // expect: region
    String8 u = text_of(r);
    look(u);
}
//@ quiet : Remote 'r ptr -> unit
void quiet(Remote *r) { again(r); }       // expect: region
typedef struct { Arena *arena, *nodes; Out out; } Index;
//@ type Index ('r : region)
//@ Index.arena : own Arena 'r ptr 'r
//@ Index.nodes : own Arena 'r ptr 'r
//@ Index.out : own Out 'r
//@ idx_make : unit -> own Index 's ptr 's
Index *idx_make(void) {
    Arena *arena = ArenaAlloc(MB(1));
    Index *ix = PushStruct(arena, Index);
    ix->arena = arena;
    ix->nodes = ArenaAlloc(MB(1));
    ix->out = OutMake();
    return ix;
}
//@ idx_make_bad : unit -> own Index 's ptr 's
Index *idx_make_bad(void) {
    Arena *arena = ArenaAlloc(MB(1));
    Index *ix = PushStruct(arena, Index);
    ix->arena = arena;
    ix->nodes = ArenaAlloc(MB(1));
    return ix;                            // expect: own
}
//@ idx_release : own Index 'r ptr -> unit
void idx_release(Index *ix) {
    ArenaRelease(ix->nodes);
    ArenaRelease(ix->out.arena);
    ArenaRelease(ix->arena);
}
//@ idx_release_bad : own Index 'r ptr -> unit
void idx_release_bad(Index *ix) {         // expect: own
    ArenaRelease(ix->nodes);
    ArenaRelease(ix->arena);
}
//@ uses_index : b32 -> unit
void uses_index(b32 early) {
    Index *ix = idx_make();
    if (early)
        return;                           // expect: own
    idx_release(ix);
    look(Str8F(ix->nodes, "x"));          // expect: own
}
//@ joins : u32 -> unit
void joins(u32 n) {
    Out total = OutMake();
    for (u32 i = 0; i < n; i++) {
        Out joined = OutMake();
        ArenaRelease(total.arena);
        total = joined;
    }
    String8 s = Str8F(total.arena, "x");
    ArenaClear(total.arena);
    look(s);                              // expect: region
    ArenaRelease(total.arena);
}
//@ scratchy : unit -> unit
void scratchy(void) {
    ArenaTemp t = ScratchGet(0, 0);
    ArenaClear(t.arena);                  // expect: region
    ScratchRelease(t);
}

//@ told_or_not : Remote 'r ptr -> b32 -> unit
void told_or_not(Remote *r, b32 yes) {
    if (!r->kept)
        r->kept = ArenaAlloc(MB(1));
    Arena *looks = r->kept;
    look(Str8F(looks, "x"));
    Arena *mine = yes ? ArenaAlloc(MB(1)) : 0;
    look(mine ? Str8F(mine, "y") : Str8Lit(""));
    if (mine)
        ArenaRelease(mine);
}
//@ borrows : Arena 'r ptr 'r -> String8 'r
String8 borrows(Arena *arena) {
    Out o = { .arena = arena };
    return Str8F(o.arena, "x");
}
//@ not_its_own : Remote 'r ptr -> Arena 'r ptr 'r -> unit
void not_its_own(Remote *r, Arena *arena) {
    r->kept = arena;                      // expect: own own
}
//@ two : unit -> unit
void two(void) {
    Arena *a = ArenaAlloc(MB(1));
    Arena *b = ArenaAlloc(MB(1));
    String8 in_a = Str8F(a, "x");
    ArenaRelease(a);
    look(Str8F(b, "y"));
    look(in_a);                           // expect: region
    ArenaRelease(b);
}

typedef struct { Remote *remote; } App;
//@ type App ('r : region)
//@ App.remote : own Remote 'r ptr 'r option
//@ remote_free : own Remote 'r ptr -> unit
void remote_free(Remote *r) {
    if (r->kept)
        ArenaRelease(r->kept);
}
//@ taken_out : clears App 'r ptr -> unit
void taken_out(App *a) {
    Remote *r = a->remote;
    if (!r)
        return;
    a->remote = 0;
    remote_free(r);
}
//@ taken_and_lost : App 'r ptr -> unit
void taken_and_lost(App *a) {
    Remote *r = a->remote;
    a->remote = 0;
    if (r && r->kept)
        look(text_of(r));
} // expect: own
//@ taken_and_not_told : App 'r ptr -> unit
void taken_and_not_told(App *a) {
    Remote *r = a->remote;
    a->remote = 0;
    if (r)
        remote_free(r);                   // expect: region
}
//@ looked_at_twice : App 'r ptr -> Remote 'r ptr 'r -> unit
void looked_at_twice(App *a, Remote *other) {
    Remote *r = a->remote;
    r = other;
    look(text_of(r));
    a->remote = 0;                        // expect: own
}

//@ type Item ('r : region)
//@ Item.name : String8 'r
typedef struct { String8 name; } Item;
//@ type Shown ('r : region)
//@ Shown.ix : own Index 'r ptr 'r option
//@ Shown.arena : own Arena 'r ptr 'r option
//@ Shown.items : Item 'r ptr 'r
typedef struct { Index *ix; Arena *arena; Item *items; } Shown;
//@ show : clears Shown 'r ptr -> own Index 'r ptr 'r -> unit
void show(Shown *v, Index *ix) {
    Index *old = v->ix;
    Item *was = v->items;
    Arena *next = ArenaAlloc(MB(1));
    Item *items = PushStruct(next, Item);
    items->name = Str8Lit("x");
    v->ix = 0;
    if (old)
        idx_release(old);
    if (v->arena)
        ArenaRelease(v->arena);
    look(was->name);                      // expect: region
    v->arena = next;
    v->ix = ix;
    v->items = items;
    look(v->items->name);
    look(Str8F(next, "x"));
}
//@ show_again : clears Shown 'r ptr -> unit
void show_again(Shown *v) {
    Arena *next = ArenaAlloc(MB(1));
    Item *items = PushStruct(next, Item);
    if (v->arena)
        ArenaRelease(v->arena);
    v->arena = next;
    v->items = items;
    ArenaRelease(v->arena);
    v->arena = 0;
    look(items->name);                    // expect: region
}

typedef struct { Arena *arena, *more; } Two;
//@ type Two ('r : region)
//@ Two.arena : own Arena 'r ptr 'r
//@ Two.more : own Arena 'r ptr 'r option
//@ two_end : own Two 'r ptr -> unit
void two_end(Two *t) {                    // expect: own
    ArenaRelease(t->arena);
}
//@ two_swapped : clears Shown 'r ptr -> own Index 'r ptr 'r -> unit
void two_swapped(Shown *v, Index *ix) {
    Index *old = v->ix;
    if (old && old != ix)
        look(Str8Lit("x"));
    v->ix = ix;
} // expect: own
//@ two_replaced : clears Shown 'r ptr -> own Index 'r ptr 'r -> unit
void two_replaced(Shown *v, Index *ix) {
    Index *old = v->ix;
    if (old)
        idx_release(old);
    v->ix = ix;
}

typedef struct { Arena *first, *arena; } Late;
//@ type Late ('r : region)
//@ Late.first : own Arena 'r ptr 'r option
//@ Late.arena : own Arena 'r ptr 'r
//@ late_make : unit -> own Late 's ptr 's
Late *late_make(void);
//@ in_a_loop : u32 -> unit
void in_a_loop(u32 n) {
    while (n--) {
        Late *l = late_make();
        look(Str8F(l->arena, "x"));
    } // expect: own
}

//@ late_maybe : own Late 'r ptr option -> unit
void late_maybe(Late *l) {
    if (l && l->first)
        ArenaRelease(l->first);
    if (!l)
        return;
    ArenaRelease(l->arena);
}
//@ late_asked : own Late 'r ptr -> unit
void late_asked(Late *l) {
    if (l->first)
        ArenaRelease(l->first);
    ArenaRelease(l->arena);
    if (l && l->first)                    // expect: own
        look(Str8Lit("x"));
}
//@ late_partly : own Late 'r ptr -> u32 -> unit
void late_partly(Late *l, u32 n) { // expect: own
    ArenaRelease(l->arena);
    if (n && l->first)
        ArenaRelease(l->first);
}
