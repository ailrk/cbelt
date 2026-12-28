#include <cbelt.h>
#include <stdio.h>

typedef struct { u8 b[32]; } Hash;
b32 same(Hash a, Hash b);
void show_object(Hash id);
void walk(Hash tree);

void brands(Hash c, Hash t, Hash text) {
    show_object(c);
    walk(t);
    walk(c);               // expect: brand
    show_object(text);     // expect: brand
    same(c, t);            // expect: brand
}

typedef struct { u32 size; } Node;
typedef struct { u32 src, name; } Edge;
typedef struct { u32 count; Node *nodes COUNTED(count); } Index;
void open_node(u32 at);

u32 numbers(Index const *ix, Edge const *e, u32 raw) {
    open_node(e->src);
    open_node(e->src + 1);
    open_node(raw);                    // expect: brand
    u32 size = ix->nodes[e->src].size;
    size += ix->nodes[e->name].size;   // expect: brand
    return size;
}

typedef struct { u32 n; } Item;
CBELT_SLICE(ItemSlice, Item);

Item *find(ItemSlice all, u32 n) {
    for (usize i = 0; i < all.count; i++)
        if (all.v[i].n == n)
            return &all.v[i];
    return 0;
}
u32 count_bad(ItemSlice all) {
    return find(all, 3)->n;    // expect: option
}
u32 count_of(ItemSlice all) {
    Item *it = find(all, 3);
    return it ? it->n : 0;
}

b32 is_there(char const *path) {
    FILE *f = fopen(path, "r");
    return f != 0;             // expect: own
}
