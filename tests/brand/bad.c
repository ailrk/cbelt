/* `expect: RULE`, as in tests/lint/bad.c */
#include "ids.h"
#include <cbelt.h>
#include <cbelt_lib.h>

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
    Hash const both[2] = { c, t };
    kind_of(both[0]);
    read_commit(both[0]);                 // expect: brand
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
//@ arrays.only_commits : HashArray commit 'a
void arrays(Arena *arena, Hash c, Hash t) {
    HashArray a = { 0 };
    HashArrayPush(arena, &a, c);
    HashArrayPush(arena, &a, t);
    HashSlice s = HashSliceSub(HashArrayView(a), 0, 1);
    kind_of(s.v[0]);
    read_tree(s.v[0]);                    // expect: brand
    HashArray only_commits = { 0 };
    HashArrayPush(arena, &only_commits, c);
    HashArrayPush(arena, &only_commits, t); // expect: brand
    HashArrayCutInPlace(arena, &only_commits, 1);
    read_commit(only_commits.v[0]);
}

//@ generic : Hash 'k -> Link 'k 'r ptr -> Hash 'j -> Hash 'k
Hash generic(Hash a, Link *l, Hash other) {
    for (Link *n = l; n; n = n->next)
        if (same(n->id, a))
            return n->id;
    read_commit(a);                       // expect: brand
    return other;                         // expect: brand
}

// next line, expect: kind
//@ Nothing_Such : Is commit
//@ kinds : Hash commit -> Hash tree -> Hash object -> unit
void kinds(Hash c, Hash t, Hash some) {
    read_commit(store(Is_Commit, 1));
    read_commit(store(Is_Tree, 1));       // expect: brand
    load(c, Is_Commit);
    load(c, Is_Tree);                     // expect: brand
    load(some, Is_Tree);
    Is want = Is_Tree;
    load(t, want);
    load(c, want);                        // expect: brand
    if (is_what(some) == Is_Commit)
        load(some, Is_Commit);
}

//@ is_object : Hash object -> b32
b32 is_object(Hash h);
//@ stored : Hash ('k : object) -> Hash 'k
Hash stored(Hash h);
//@ make_content : unit -> Hash content
Hash make_content(void);

//@ groups : Arena 'r ptr -> Hash commit -> Hash tree -> Hash content -> Hash object -> unit
void groups(Arena *arena, Hash c, Hash t, Hash text, Hash some) {
    is_object(c);
    is_object(some);
    is_object(text);                      // expect: brand
    kind_of(text);
    read_commit(some);                    // expect: brand
    read_commit(stored(c));
    read_commit(stored(t));               // expect: brand
    stored(text);                         // expect: brand
    HashArray objects = { 0 };
    HashArrayPush(arena, &objects, c);
    HashArrayPush(arena, &objects, t);
    is_object(objects.v[0]);
    HashArray all = { 0 };
    HashArrayPush(arena, &all, c);
    HashArrayPush(arena, &all, text);
    is_object(all.v[0]);                  // expect: brand
}

//@ bounded : Hash ('k : object) -> Hash 'j -> Hash 'k
Hash bounded(Hash h, Hash other) {
    is_object(h);
    is_object(other);                     // expect: brand
    read_commit(h);                       // expect: brand
    return stored(h);
}

/* the order of the lines is no matter */
//@ order_a : Hash commit -> Hash tree -> b32 -> unit
void order_a(Hash c, Hash t, b32 yes) {
    Hash x = c;
    if (yes)
        x = t;
    is_object(x);
    read_commit(x);                       // expect: brand
}
//@ order_b : Hash commit -> Hash tree -> b32 -> unit
void order_b(Hash c, Hash t, b32 yes) {
    Hash x = t;
    if (yes)
        x = c;
    is_object(x);
    read_commit(x);                       // expect: brand
}
//@ order_loop : Hash commit -> Hash tree -> u32 -> unit
void order_loop(Hash c, Hash t, u32 n) {
    Hash x = c;
    for (u32 i = 0; i < n; i++) {
        read_commit(x);                   // expect: brand
        x = t;
    }
}

typedef struct { Hash left_out; Hash id; u32 n; } Loose; // expect: kind
Slice(LooseHashes, Hash);           // expect: kind kind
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
//@ type Nothing ('k : hash)
// next line, expect: kind
//@ type Loose ('k : objects)
// next line, expect: signature
//@ kind empty =
// next line, expect: kind
//@ kind ring = ring | other
