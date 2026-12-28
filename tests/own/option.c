/* what may be 0 is tested first: marked as in tests/lint/bad.c */
#include <cbelt.h>
#include <cbelt_lib.h>
typedef struct Item Item;
struct Item {
    Item *next, *owner;
    u32 n;
};
//@ type Item ('r : region)
//@ Item.next : Item 'r ptr 'r option
//@ Item.owner : Item 'r ptr 'r
//@ find : Item 'r ptr 'r option -> u32 -> Item 'r ptr 'r option
Item *find(Item *first, u32 n) {
    for (Item *i = first; i; i = i->next)
        if (i->n == n)
            return i;
    return 0;
}
//@ take : Item 'r ptr -> u32
u32 take(Item *i) {
    return i->n + i->owner->n;
}
//@ out_of : Item 'r ptr -> Item 'r ptr 'r option ptr -> b32
b32 out_of(Item *i, Item **out) {
    *out = i->next;
    return *out != 0;
}
//@ fine : Item 'r ptr 'r -> b32 -> u32
u32 fine(Item *i, b32 yes) {
    Item *f = find(i, 1);
    if (!f)
        return 0;
    u32 n = take(f);
    Item *g = find(i, 2);
    if (g && g->n)
        n += take(g);
    n += g ? g->n : 0;
    if (g == 0 || g->n == 2)
        n++;
    Item *h = yes ? find(i, 3) : i;
    while (h) {
        n += h->n;
        h = h->next;
    }
    if (i->next)
        n += i->next->n;
    if ((h = find(i, 4)))
        n += h->n;
    Item *k = find(i, 5);
    if (!k)
        k = i;
    n += k->n + (u32)sizeof(*h);
    Item *o = 0;
    if (out_of(i, &o) && o)
        n += o->n;
    return n;
}
//@ wrong : Item 'r ptr 'r -> u32
u32 wrong(Item *i) {
    Item *f = find(i, 1);
    u32 n = f->n;                         // expect: option
    n += f->n;
    n += take(find(i, 2));                // expect: option
    n += find(i, 3)->n;                   // expect: option
    n += i->next->n;                      // expect: option
    n += take(0);                         // expect: option
    Item *g = find(i, 4);
    if (!g)
        n += g->n;                        // expect: option
    if (g || n)
        n += (*g).n;                      // expect: option
    Item *o = i;
    out_of(i, &o);
    return n + o->n;                      // expect: option
}
//@ written : Item 'r ptr 'r -> Item 'r ptr 'r -> u32
u32 written(Item *i, Item *j) {
    u32 n = 0;
    if (i->next) {
        i->next = find(j, 1);
        n += i->next->n;                  // expect: option
    }
    if (i->next) {
        take(i);
        n += i->next->n;                  // expect: option
    }
    Item *last = 0;
    for (Item *k = i; k; k = k->next)
        last = k;
    return n + last->n;                   // expect: option
}
//@ gives : Item 'r ptr 'r -> Item 'r ptr 'r
Item *gives(Item *i) {
    if (i->n)
        return i->next;                   // expect: option
    return 0;                             // expect: option
}
//@ in_map : HashMap 'r ptr -> u64 -> u64
u64 in_map(HashMap *m, u64 key) {
    u64 *there = HashMapFind(m, key);
    u64 *made = HashMapAdd(m, key, 0);
    if (there)
        key += *there;
    return key + *made;                   // expect: option
}
