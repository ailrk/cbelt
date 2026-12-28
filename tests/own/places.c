/* What ends is what a thing owns, not all it points to: a table of somebody's values,
 * an expression with the caller's variables. Marked as in tests/lint/bad.c */
#include <cbelt.h>
#include <cbelt_lib.h>
#include <stdbool.h>
typedef struct {
    String8 key;
    void *value;
} Entry;
//@ type Entry ('v : region) ('k : region)
//@ Entry.key : String8 'k
//@ Entry.value : unit ptr 'v
CBELT_SLICE(EntrySlice, Entry);
CBELT_HEAP_ARRAY(Entries, EntrySlice, Entry);
//@ type EntrySlice ('v : region) ('k : region) ('r : region)
//@ EntrySlice.v : Entry 'v 'k ptr 'r
//@ type Entries ('v : region) ('k : region) ('r : region)
//@ Entries.v : own Entry 'v 'k ptr 'r option
typedef struct {
    Arena *keys;
    Entries slots;
} Table;
//@ heap type Table ('v : region) ('k : region) ('r : region)
//@ Table.keys : own Arena 'k ptr 'k
//@ Table.slots : own Entries 'v 'k 'r
typedef struct {
    Table *table;
    usize at;
} Walker;
//@ type Walker ('v : region) ('k : region) ('r : region)
//@ Walker.table : Table 'v 'k 'r ptr 'r

//@ look : unit const ptr -> unit
void look(void const *p);
//@ look_key : String8 'a -> unit
void look_key(String8 s);
//@ table_make : unit -> own Table 'v 'k 's ptr 's
Table *table_make(void);
//@ walk : Table 'v 'k 'r ptr 'r -> Walker 'v 'k 'r
Walker walk(Table *t);
//@ walk_next : Walker 'v 'k 'r ptr -> bool
bool walk_next(Walker *w);

//@ table_free : own Table 'v 'k 'r ptr -> unit
void table_free(Table *t) {
    ArenaRelease(t->keys);
    EntriesRelease(&t->slots);
    HeapFree(t);
}
//@ table_put : clears Table 'v 'k 'r ptr -> String8 'a -> unit ptr 'v -> unit
void table_put(Table *t, String8 key, void *value) {
    EntriesAppend(&t->slots, (Entry){ Str8Copy(t->keys, key), value });
}
//@ table_put_quiet : Table 'v 'k 'r ptr -> String8 'k -> unit ptr 'v -> unit
void table_put_quiet(Table *t, String8 key, void *value) {
    Entries bigger = { 0 };
    EntriesAppend(&bigger, (Entry){ key, value });
    EntriesRelease(&t->slots);                      // expect: region
    t->slots = bigger;
}
//@ table_put_short : clears Table 'v 'k 'r ptr -> String8 'a -> unit ptr 'v -> unit
void table_put_short(Table *t, String8 key, void *value) {
    EntriesAppend(&t->slots, (Entry){ key, value }); // expect: region
}
//@ first_value : Table 'v 'k 'r ptr -> unit ptr 'v
void *first_value(Table *t) {
    return t->slots.v[0].value;
}
//@ values_stay : unit ptr 'v -> unit
void values_stay(void *one) {
    Table *t = table_make();
    table_put(t, Str8Lit("a"), one);
    void *a = first_value(t);
    table_put(t, Str8Lit("b"), one);
    look(a);
    table_free(t);
    look(a);
    look(one);
}
//@ keys_go : unit ptr 'v -> unit
void keys_go(void *one) {
    Table *t = table_make();
    table_put(t, Str8Lit("a"), one);
    String8 key = t->slots.v[0].key;
    table_free(t);
    look_key(key);                                  // expect: region
}
//@ put_while_walking : clears Table 'v 'k 'r ptr 'r -> unit ptr 'v -> unit
void put_while_walking(Table *t, void *one) {
    Walker w = walk(t);
    while (walk_next(&w))                           // expect: region
        table_put(t, Str8Lit("more"), one);
}
