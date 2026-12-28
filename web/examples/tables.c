#include <cbelt.h>

typedef struct {
    u32 nodes;
    f32 *x COUNTED(nodes);
    f32 *y COUNTED(nodes);
    u8 *is_open COUNTED(nodes);
} View;

void view_make(Arena *arena, View *v, u32 n) {
    MakeTables(v->nodes, n) {
        MakeTable(arena, v->x);
        MakeTable(arena, v->y);
        MakeTable(arena, v->is_open);
    }
}

void view_make_bad(Arena *arena, View *v, u32 n) {
    MakeTables(v->nodes, n) {    // expect: forged-slice
        MakeTable(arena, v->x);
        MakeTable(arena, v->y);
    }
}
