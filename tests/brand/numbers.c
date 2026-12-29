/* newtypes: `expect: RULE`, as in bad.c */
#include "numbers.h"
#include <cbelt.h>
#include <cbelt_lib.h>

//@ uses : Node ptr -> Edge ptr -> u32 -> Ix node
u32 uses(Node *n, Edge *e, u32 raw) {
    is_open(e->src);
    is_open(e->src_id);                   // expect: brand
    is_open(node_of(e->src_id));
    node_of(e->src);                      // expect: brand
    is_open(raw);                         // expect: brand
    is_open(NODE_NONE);
    is_open(n->count);                    // expect: brand
    plain(e->src);
    u32 at = find_node(Str8Lit("a"));
    while (at != NODE_NONE && is_open(at))
        at = n->next;
    node_of(at);                          // expect: brand
    if (at == e->src_id)                  // expect: brand
        return NODE_NONE;
    if (at == raw)
        return at;
    u32 left, right;
    split(at, &left, &right);
    is_open(left);
    node_of(right);                       // expect: brand
    n->parent = e->src;
    n->parent = e->src_id;                // expect: brand
    n->parent = (u32)raw;                 // expect: brand
    is_open(first_of(at));
    node_of(first_of(at));                // expect: brand
    return e->src_id;                     // expect: brand
}

//@ arithmetic : Ix node -> Ix node -> Ix string -> u32 -> unit
void arithmetic(u32 a, u32 b, u32 id, u32 raw) {
    is_open(a + 1);
    is_open(a + raw);
    is_open(raw + a);
    is_open(a - 1);
    is_open(a + b);                       // expect: brand brand
    is_open(a - b);                       // expect: brand
    plain(a - b);
    plain(a - id);                        // expect: brand
    is_open(a * 2);                       // expect: brand
    for (u32 i = 0; i < raw; i++)
        is_open(i);
    u32 both = 0;
    is_open(both);
    node_of(both);                        // expect: brand
    u32 step = a;
    step += 1;
    is_open(step);
    u32 mixed = a;
    mixed = raw;
    is_open(mixed);                       // expect: brand
    u32 seen[4] = { 0 };
    seen[0] = a;
    is_open(seen[1]);
    node_of(seen[1]);                     // expect: brand
}

//@ times : Edge ptr -> unit
void times(Edge *e) {
    e->at_ms = now_ms();
    sleep_ns(e->at_ms);                   // expect: brand
    sleep_ns(1000);
    u64 passed = now_ms() - e->at_ms;
    sleep_ns(passed * 1000000);           // expect: brand
    if (e->at_ms > now_ms() + 5)
        e->at_ms = 0;
#define CBELT_UNSAFE "milliseconds to nanoseconds"
    u64 ns = passed * 1000000;
#undef CBELT_UNSAFE
    sleep_ns(ns);
}

typedef struct { u32 count, name_count, plain_count; Node *nodes COUNTED(count); u32 *names COUNTED(name_count); u32 *raws COUNTED(plain_count); } Table;
//@ Table.nodes : Node ptr static by Ix node
//@ Table.names : Ix string ptr static by Ix node
//@ Table.raws : u32 ptr static by Ix string
typedef struct { u32 count; u32 *v COUNTED(count); u32 last; } Odd;
// next line, expect: kind
//@ Odd.v : u32 ptr static by u32
// next line, expect: kind
//@ Odd.last : u32 by Ix node
Slice(Heads, u32);
//@ type Heads ('r : region)
//@ Heads.v : Ix node ptr 'r by Ix string

//@ indexed : Table ptr -> Heads 'r -> Ix node -> Ix string -> u32 -> u32
u32 indexed(Table *t, Heads heads, u32 node, u32 id, u32 raw) {
    t->nodes[node].count = 1;
    t->nodes[id].count = 1;               // expect: brand
    t->nodes[t->names[node]].count = 1;   // expect: brand
    t->nodes[raw].count = 1;
    u32 child = t->nodes[node].next;
    t->raws[child] = 1;                   // expect: brand
    t->raws[t->names[child]] = 1;
    (&t->nodes[id])->count = 1;           // expect: brand
    is_open(heads.v[id]);
    is_open(heads.v[node]);               // expect: brand
    u32 total = 0;
    for (u32 i = 0; i < t->count && i < t->plain_count; i++)
        total += t->nodes[i].count + t->raws[i];
    u32 lo = 0, hi = t->count;
    while (lo < hi) {
        u32 mid = (lo + hi) / 2;
        if (t->nodes[mid].count)
            hi = mid;
        else
            lo = mid + 1;
    }
    return total;
}

//@ made : Table ptr -> Arena static ptr static -> Ix string -> unit
void made(Table *t, Arena *arena, u32 id) {
    MakeCounted(arena, t->names, t->name_count, 4);
    t->names[0] = id;
    PushCountedInPlace(arena, t->names, t->name_count);
    t->nodes[t->names[t->name_count - 1]].count = 1; // expect: brand
    CutCountedInPlace(arena, t->names, t->name_count, 2);
}

/* what a comparison is given is a void * in C, and its signature says more */
//@ by_name : Ix string const ptr -> Ix string const ptr -> Table const ptr -> int
int by_name(void const *a, void const *b, void const *table) {
    Table const *t = (Table const *)table;
    u32 x = *(u32 const *)a;
    u32 y = *(u32 const *)b;
    t->nodes[*(u32 const *)a].count = 1; // expect: brand
    return t->raws[x] < t->raws[y] ? -1 : x > y;
}
