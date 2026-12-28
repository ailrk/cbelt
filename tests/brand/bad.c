/* `expect: RULE`, as in tests/lint/bad.c */
#include "ids.h"
#include <cbelt.h>
#include <cbelt_short.h>

//@ calls : Hash commit -> Hash tree -> u32
u32 calls(Hash c, Hash t) {
    read_commit(c);
    read_commit(t);                       // expect: brand
    read_tree(read_commit(c).tree);
    read_tree(c);                         // expect: brand
    Commit commit = read_commit(c);
    read_tree(commit.tree);
    read_commit(commit.tree);             // expect: brand
    for (u32 i = 0; i < commit.parents.count; i++) {
        read_commit(commit.parents.v[i]);
        read_tree(commit.parents.v[i]);   // expect: brand
    }
    kind_of(c);
    kind_of(t);
    same(c, c);
    return same(c, t);                    // expect: brand
}

//@ flows : Hash commit -> Hash tree -> Hash any -> b32 -> Hash commit
Hash flows(Hash c, Hash t, Hash some, b32 yes) {
    Hash x = c;
    read_tree(x);                         // expect: brand
    Hash y;
    y = t;
    read_commit(y);                       // expect: brand
    Hash z = { 0 };
    read_commit(z);
    read_tree(z);                         // expect: brand
    Hash found;
    if (find(Str8Lit("main"), &found))
        read_tree(found);                 // expect: brand
    read_commit(some);                    // expect: brand
    Hash *p = &t;
    read_commit(*p);                      // expect: brand
    Hash const both[2] = { c, t };        // expect: brand
    Unused(both);
    kind_of(yes ? c : t);
    read_commit(yes ? c : t);             // expect: brand
    read_commit(yes ? c : x);
    put(&c, 1);
    fill(&c, 1);                          // expect: brand
    keep(&c);
    Commit made = { .tree = c, .time = 1 }; // expect: brand
    made = (Commit){ t, { 0 }, 2 };
    made = (Commit){ c, { 0 }, 2 };       // expect: brand
    made.tree = c;                        // expect: brand
    made.tree = t;
#define CBELT_UNSAFE "we know better"
    read_commit(t);
#undef CBELT_UNSAFE
    return t;                             // expect: brand
}

//@ arrays : Arena 'r ptr -> Hash commit -> Hash tree -> unit
//@ arrays.mixed : HashArray any
void arrays(Arena *arena, Hash c, Hash t) {
    HashArray a = { 0 };
    HashArrayPush(arena, &a, c);
    HashArrayPush(arena, &a, t);          // expect: brand
    HashSlice s = HashSliceSub(HashArrayView(a), 0, 1);
    read_tree(s.v[0]);                    // expect: brand
    HashArray mixed = { 0 };
    HashArrayPush(arena, &mixed, c);
    HashArrayPush(arena, &mixed, t);
    read_tree(mixed.v[0]);                // expect: brand
}

//@ generic : Hash 'k -> Link 'k ptr -> Hash 'j -> Hash 'k
Hash generic(Hash a, Link *l, Hash other) {
    for (Link *n = l; n; n = n->next)
        if (same(n->id, a))
            return n->id;
    read_commit(a);                       // expect: brand
    return other;                         // expect: brand
}

typedef struct { Hash left_out; Hash id; u32 n; } Loose; // expect: kind
CBELT_SLICE(LooseHashes, Hash);           // expect: kind
//@ Loose.id : Hash commit
// next line, expect: signature
//@ Loose.n : u64
// next line, expect: kind
//@ Loose.gone : u32
// next line, expect: kind signature
//@ Loose.n : Hash
// next line, expect: kind
//@ typo : Hash comit -> unit
void typo(Hash h);
// next line, expect: kind
//@ too_many : Hash commit tree -> u32 -> unit
void too_many(Hash h, u32 a);
// next line, expect: kind
//@ not_taken : u32 commit -> unit
void not_taken(u32 a);
// next line, expect: kind
//@ region_brand : String8 commit -> unit
void region_brand(String8 s);
// next line, expect: kind
//@ two_kinds : Hash 'a -> String8 'a -> unit
void two_kinds(Hash h, String8 s);
// next line, expect: kind
//@ type Nothing ('k : object)
// next line, expect: kind
//@ type Loose ('k : objects)
// next line, expect: signature
//@ kind empty =
