/* a tag tells what is hidden: marked as in bad.c */
#include "ids.h"
#include <cbelt.h>
#include <cbelt_short.h>

typedef struct { Is kind; Hash id; u32 n; } Entry;
//@ type Entry (?'k : object)
//@ Entry.kind : Is 'k
//@ Entry.id : Hash 'k
CBELT_SLICE(Entries, Entry);
//@ type Entries ('r : region)

typedef enum { Leaf, Branch } Shape;
//@ type Shape ('k : object)
//@ Leaf : Shape chunk
//@ Branch : Shape tree
typedef struct { Shape shape; Hash id; } Part;
//@ type Part (?'k : object)
//@ Part.shape : Shape 'k
//@ Part.id : Hash 'k

//@ read_chunk : Hash chunk -> unit
void read_chunk(Hash id);
//@ any_object : Hash ('k : object) -> unit
void any_object(Hash id);
//@ change : Entry ptr -> unit
void change(Entry *e);
//@ look : Entry const ptr -> unit
void look(Entry const *e);
//@ next : unit -> Entry ptr
Entry *next(void);

//@ asks : Entry ptr -> Part ptr -> b32 -> unit
void asks(Entry *e, Part *p, b32 other) {
    any_object(e->id);
    read_commit(e->id);                   // expect: brand
    if (e->kind == Is_Commit) {
        read_commit(e->id);
        read_tree(e->id);                 // expect: brand
        look(e);
        read_commit(e->id);
    } else {
        read_tree(e->id);                 // expect: brand
        any_object(e->id);
    }
    read_commit(e->id);                   // expect: brand
    if (Is_Tree == e->kind && other)
        read_tree(e->id);
    if (e->kind == Is_Tree || other)
        read_tree(e->id);                 // expect: brand
    if (!(e->kind != Is_Tree || other))
        read_tree(e->id);
    if (p->shape == Leaf)
        read_chunk(p->id);
    else
        read_tree(p->id);
    e->kind == Is_Tree ? read_tree(e->id) : read_tree(e->id); // expect: brand
    b32 yes = e->kind == Is_Tree && read_tree(e->id);
    Unused(yes);
}

//@ goes_on : Entries 'r -> Entry -> unit
void goes_on(Entries s, Entry mine) {
    for (u32 i = 0; i < s.count; i++) {
        Entry *e = &s.v[i];
        if (e->kind != Is_Tree)
            continue;
        read_tree(e->id);
    }
    for (u32 i = 0; i < s.count; i++) {
        if (s.v[i].kind != Is_Tree)
            break;
        read_tree(s.v[i].id);
        read_tree(s.v[0].id);             // expect: brand
        i++;
        read_tree(s.v[i].id);             // expect: brand
    }
    if (mine.kind != Is_Commit)
        return;
    read_commit(mine.id);
}

//@ no_longer : Entry ptr -> Entry ptr -> unit
void no_longer(Entry *e, Entry *other) {
    if (e->kind == Is_Tree) {
        change(e);
        read_tree(e->id);                 // expect: brand
    }
    if (e->kind == Is_Tree) {
        e = other;
        read_tree(e->id);                 // expect: brand
    }
    if (e->kind == Is_Tree) {
        e->kind = Is_Commit;
        read_tree(e->id);                 // expect: brand
    }
    if (e->kind == Is_Tree)
        read_tree(other->id);             // expect: brand
    if (next()->kind == Is_Tree)
        read_tree(next()->id);            // expect: brand
}

//@ makes : Hash commit -> Hash tree -> Hash object -> Entry
Entry makes(Hash c, Hash t, Hash some) {
    Entry a = { .kind = Is_Commit, .id = c };
    Entry b = { .kind = Is_Commit, .id = t }; // expect: brand
    Entry d = { Is_Tree, t, 1 };
    d = (Entry){ Is_Tree, c, 1 };         // expect: brand
    d = (Entry){ is_what(some), some, 1 };
    Unused(b);
    Unused(d);
    return a;
}
