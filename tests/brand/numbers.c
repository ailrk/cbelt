/* newtypes: `expect: RULE`, as in bad.c */
#include "numbers.h"
#include <cbelt.h>
#include <cbelt_short.h>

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
