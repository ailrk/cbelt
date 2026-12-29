/* nothing goes where it would outlive its scope: `expect: RULE`, as in tests/lint/bad.c */
#include "where.h"
#include <cbelt.h>
#include <cbelt_lib.h>

//@ fine : Arena 'r ptr -> Program ptr -> String8 'a -> String8 'r
String8 fine(Arena *arena, Program *p, String8 given) {
    ArenaTemp t = ScratchGet(&arena, 1);
    String8 path = Str8PathJoin(t.arena, p->dir, given);
    String8List parts = { 0 };
    Str8ListPush(t.arena, &parts, path);
    Str8ListPush(t.arena, &parts, Str8Lit("x"));
    Str8ListPush(t.arena, &parts, given);
    String8 result = Str8ListJoin(arena, &parts, Str8Lit("/"));
    ScratchRelease(t);
    look(result);
    look(given);
    return result;
}

//@ escapes : Arena 'r ptr -> String8 'a -> String8 'r
String8 escapes(Arena *arena, String8 given) {
    ArenaTemp t = ScratchGet(&arena, 1);
    String8 s = Str8Copy(t.arena, given);
    ScratchRelease(t);
    if (given.size > 9)
        return given;                     // expect: region
    if (given.size > 8)
        return Str8Lit("eight");
    if (given.size > 7)
        return Str8Copy(arena, s);        // expect: region
    return s;                             // expect: region region
}

//@ after : String8 'a -> unit
void after(String8 given) {
    ArenaTemp t = ScratchGet(0, 0);
    String8 s = Str8Copy(t.arena, given);
    String8 cut = Str8Trim(s);
    Arena *kept = t.arena;
    u32 *numbers = PushArray(t.arena, u32, 4);
    U32Slice slice = U32SliceMake(t.arena, 4);
    look(cut);
    ScratchRelease(t);
    look(s);                              // expect: region
    look(cut);                            // expect: region
    look_at(numbers);                     // expect: region
    slice.v[0] = 1;                       // expect: region
    name_of(kept, 1);                     // expect: region
    s = given;
    look(s);
}

//@ values : String8 'a -> Item 'r ptr option -> u32
u32 values(String8 given, Item *item) {
    Item none = { 0 };
    if (!item)
        item = &none;
    ArenaTemp t = ScratchGet(0, 0);
    Item made = { .name = Str8Copy(t.arena, given), .n = 3 };
    String8 s = made.name;
    ScratchRelease(t);
    u32 n = made.n + (u32)s.size + item->n;
    look(made.name);                      // expect: region
    n += s.str[0];                        // expect: region
    return n;
}

//@ names_elsewhere : Arena 'r ptr -> String8 'r -> String8 'r
String8 names_elsewhere(Arena *arena, String8 given) {
    ArenaTemp t = ScratchGet(&arena, 1);
    Names names = NamesMake(t.arena, 2);
    names.v[0] = given;
    names.v[1] = name_of(arena, 1);
    String8 first = names.v[0];
    NameArray more = { 0 };
    NameArrayPush(t.arena, &more, given);
    Names view = NameArrayView(more);
    String8 last = NamesSub(view, 0, 1).v[0];
    Names wrong = NamesMake(t.arena, 1);
    wrong.v[0] = name_of(t.arena, 1);
    String8 gone = wrong.v[0];
    ScratchRelease(t);
    look(first);
    look(last);
    look(gone);                           // expect: region
    look(names.v[0]);                     // expect: region
    look(view.v[0]);                      // expect: region
    return first;
}

//@ loops : u32 -> unit
void loops(u32 n) {
    String8 last = Str8Lit("");
    for (u32 i = 0; i < n; i++) {
        look(last);                       // expect: region
        ArenaTemp t = ScratchGet(0, 0);
        String8 now = name_of(t.arena, i);
        last = now;
        look(last);
        ScratchRelease(t);
    }
    String8 again = Str8Lit("");
    for (u32 i = 0; i < n; i++) {
        ArenaTemp t = ScratchGet(0, 0);
        again = name_of(t.arena, i);
        look(again);
        ScratchRelease(t);
    }
    look(again);                          // expect: region
}

//@ stored : Arena 'r ptr -> String8List 'r ptr -> Item 'r ptr -> unit
void stored(Arena *arena, String8List *out, Item *item) {
    ArenaTemp t = ScratchGet(&arena, 1);
    String8 s = name_of(t.arena, 1);
    Str8ListPush(arena, out, s);          // expect: region
    Str8ListPush(t.arena, out, Str8Lit("")); // expect: region
    item->name = s;                       // expect: region
    item->name = name_of(arena, 2);
    item->counts = PushArray(t.arena, u32, 1); // expect: region
    Item mine = { .name = s };
    count(&mine);
    ScratchRelease(t);
    count(&mine);                         // expect: region
}

//@ nested : unit -> unit
void nested(void) {
    ArenaTemp outer = ScratchGet(0, 0);
    StrArray names = { 0 };
    ArenaTemp inner = ScratchGet(&outer.arena, 1);
    String8 s = name_of(inner.arena, 1);
    StrArrayPush(outer.arena, &names, Str8Copy(outer.arena, s));
    StrArray both = { 0 };
    StrArrayPush(inner.arena, &both, names.v[0]);
    StrArrayPush(inner.arena, &both, s);
    StrArrayCutInPlace(inner.arena, &both, 1);
    ScratchRelease(inner);
    look(names.v[0]);
    look(both.v[0]);                      // expect: region
    ScratchRelease(outer);
    look(names.v[0]);                     // expect: region
}

//@ mixed_in : unit -> unit
void mixed_in(void) {
    ArenaTemp outer = ScratchGet(0, 0);
    StrArray names = { 0 };
    ArenaTemp inner = ScratchGet(&outer.arena, 1);
    StrArrayPush(outer.arena, &names, name_of(inner.arena, 1));
    look(names.v[0]);
    ScratchRelease(inner);
    look(names.v[0]);                     // expect: region
    ScratchRelease(outer);
}

//@ same_scratch : Arena 'r ptr -> String8 'r
String8 same_scratch(Arena *arena) {
    ArenaTemp t = ScratchGet(0, 0);
    String8 s = name_of(arena, 1);        // expect: region
    ScratchRelease(t);
    ArenaTemp a = ScratchGet(&arena, 1);
    ArenaTemp b = ScratchGet(&arena, 1);
    name_of(b.arena, 1);
    name_of(a.arena, 1);                  // expect: region
    ScratchRelease(a);                    // expect: region
    ScratchRelease(b);
    ArenaTemp here = ArenaTempBegin(arena);
    name_of(here.arena, 1);
    name_of(arena, 1);                    // expect: region
    ArenaTempEnd(here);
    return s;
}

//@ two_conflicts : Arena 'r ptr -> unit
void two_conflicts(Arena *arena) {
    ArenaTemp a = ScratchGet(&arena, 1);
    Arena *both[2] = { arena, a.arena };
    ArenaTemp b = ScratchGet(both, 2);
    name_of(a.arena, 1);
    name_of(arena, 1);
    ScratchRelease(b);
    ScratchRelease(a);
}

//@ to_main : Program ptr -> Arena 'r ptr -> unit
void to_main(Program *p, Arena *arena) {
    on_main(p->arena);
    on_main(arena);                       // expect: region
    ArenaTemp t = ScratchGet(0, 0);
    on_main(t.arena);                     // expect: region
    p->dir = name_of(t.arena, 1);         // expect: region
    p->dir = name_of(p->arena, 1);
    ScratchRelease(t);
}
//@ passed_on : Arena 'r ptr -> unit where 'r != scratch
void passed_on(Arena *arena) {
    ArenaTemp t = ScratchGet(0, 0);
    on_main(arena);
    name_of(arena, 1);
    ScratchRelease(t);
}

/* a type may say it once, for all that take one */
//@ type Screen ('p : region) ('r : region) where 'r != scratch
//@ Screen.arena : Arena 'r ptr 'r
//@ Screen.title : String8 'p
typedef struct { Arena *arena; String8 title; } Screen;
//@ type Holder ('r : region)
//@ Holder.screen : Screen static 'r ptr 'r
typedef struct { Screen *screen; } Holder;
//@ draw : Screen 'p 'r ptr -> unit
void draw(Screen *s) {
    ArenaTemp t = ScratchGet(0, 0);
    name_of(s->arena, 1);
    draw(s);
    ScratchRelease(t);
}
//@ draw_option : Screen 'p 'r const ptr option -> unit
void draw_option(Screen const *s) {
    ArenaTemp t = ScratchGet(0, 0);
    if (s)
        name_of(s->arena, 1);
    ScratchRelease(t);
}
//@ draw_held : Holder 'r ptr -> unit
void draw_held(Holder *h) {
    draw(h->screen);                      // expect: region
}
//@ draws : Arena 'r ptr 'r -> Arena static ptr static -> String8 'a -> unit
void draws(Arena *arena, Arena *lasts, String8 title) {
    Screen mine = { .arena = arena, .title = title };
    draw(&mine);                          // expect: region
    Screen good = { .arena = lasts, .title = title };
    draw(&good);
    ArenaTemp t = ScratchGet(&arena, 1);
    Screen brief = { .arena = t.arena, .title = title };
    draw(&brief);                         // expect: region
    Screen titled = { .arena = lasts, .title = name_of(t.arena, 1) };
    draw(&titled);
    ScratchRelease(t);
}
// next line, expect: kind
//@ type Program where 'r != scratch
// next line, expect: kind
//@ type Pair ('a : region) ('b : region) where 'a != 'b
typedef struct { String8 a, b; } Pair;
//@ Pair.a : String8 'a
//@ Pair.b : String8 'b

//@ on_stack : Item 'r ptr -> u32 ptr 'r
u32 *on_stack(Item *item) {
    u32 here = 1;
    look_at(&here);
    if (item->n)
        return item->counts;
    item->counts = &here;                 // expect: region
    return &here;                         // expect: region
}

static String8 g_last;
//@ to_global : Arena 'r ptr -> unit
void to_global(Arena *arena) {
    g_last = Str8Lit("lasts");
    g_last = name_of(arena, 1);           // expect: region
}

//@ either : String8 'a -> String8 'b -> String8 'a
String8 either(String8 a, String8 b) {
    look(longer(a, b));
    String8 l = longer(a, Str8Lit("b"));
    if (l.size)
        return l;
    return longer(a, b);                  // expect: region
}

//@ hands_on : unit -> own ArenaTemp 's
ArenaTemp hands_on(void) {
    ArenaTemp t = ScratchGet(0, 0);
    name_of(t.arena, 1);
    return t;
}
//@ takes : own ArenaTemp 'r -> String8 'r -> unit
void takes(ArenaTemp t, String8 s) {
    look(s);
    ScratchRelease(t);
    look(s);                              // expect: region
}

// next line, expect: kind
//@ from_nowhere : u32 -> String8 'r
String8 from_nowhere(u32 n);
// next line, expect: kind
//@ not_said : Item 'r ptr -> u32 ptr
u32 *not_said(Item *item);
// next line, expect: kind
//@ odd_where : Item 'r ptr -> unit where 'q != scratch
void odd_where(Item *item);
// next line, expect: signature
//@ bad_where : Item 'r ptr -> unit where 'r = 'q
void bad_where(Item *item);
//@ type ItemPtrs ('s : region) ('r : region)
Slice(ItemPtrs, Item *);
//@ type ItemPtrArray ('s : region) ('r : region)
GrowingArray(ItemPtrArray, ItemPtrs, Item *);
//@ first_of : ItemPtrs 's 'r -> Item 's ptr 's
Item *first_of(ItemPtrs items) {
    return items.v[0];
}
//@ list_itself : ItemPtrs 's 'r -> Item 's ptr 's ptr 's
Item **list_itself(ItemPtrs items) {
    return items.v;                       // expect: region
}
//@ kept_list : Arena 'r ptr -> Item 'r ptr 'r -> ItemPtrs 'r 'r
ItemPtrs kept_list(Arena *arena, Item *item) {
    ArenaTemp t = ScratchGet(&arena, 1);
    ItemPtrArray kept = { 0 };
    ItemPtrArrayPush(arena, &kept, item);
    ItemPtrArrayPush(arena, &kept, PushStruct(t.arena, Item)); // expect: region
    ScratchRelease(t);
    return ItemPtrArrayView(kept);
}
//@ is_it : Item 'a ptr 'a -> Item 'b ptr 'b -> b32
b32 is_it(Item *a, Item *b) {
    return a == b;
}
typedef struct { String8 s; u32 *p; void *any; u32 n; } Unsaid; // expect: kind kind
Slice(NoRegion, u32);               // expect: kind
