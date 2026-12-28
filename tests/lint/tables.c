/* Several pointers with one count in common: marked as in bad.c */
#include <cbelt.h>
typedef struct {
    u32 nodes, edges;
    u32 *box COUNTED(nodes);
    u8 *changed COUNTED(nodes);
    f64 *weight COUNTED(edges);
} View;
//@ type View ('r : region)
//@ View.box : u32 ptr 'r
//@ View.changed : u8 ptr 'r
//@ View.weight : f64 ptr 'r
Slice(U32s, u32);
//@ type U32s ('r : region)

//@ right : Arena 'r ptr -> View 'r ptr -> usize -> unit
void right(Arena *arena, View *v, usize n) {
    MakeTables(v->nodes, n) {
        MakeTable(arena, v->box);
        MakeTable(arena, v->changed);
    }
    MakeCounted(arena, v->weight, v->edges, n * 2);
    RemakeTable(arena, v->changed, v->nodes);
    CutCounted(v->box, v->nodes, 3);
}
//@ taken_over : Arena 'r ptr -> View 'r ptr -> U32s 'r -> unit
void taken_over(Arena *arena, View *v, U32s s) {
    MakeTables(v->nodes, s.count) {
        SetTable(v->box, s);
        MakeTable(arena, v->changed);
    }
}
//@ taken_short : View 'r ptr -> U32s 'r -> unit
void taken_short(View *v, U32s s) {
    MakeTables(v->nodes, s.count) {                  // expect: forged-slice
        SetTable(v->box, s);
    }
}
//@ one_by_one : Arena 'r ptr -> View 'r ptr -> usize -> unit
void one_by_one(Arena *arena, View *v, usize n) {
    MakeCounted(arena, v->box, v->nodes, n);         // expect: forged-slice
    MakeCounted(arena, v->changed, v->nodes, n * 2); // expect: forged-slice
}
//@ from_slice : View 'r ptr -> U32s 'r -> unit
void from_slice(View *v, U32s s) {
    SetCounted(v->box, v->nodes, s);                 // expect: forged-slice
}
//@ one_more : Arena 'r ptr -> View 'r ptr -> unit
void one_more(Arena *arena, View *v) {
    PushCountedInPlace(arena, v->box, v->nodes);     // expect: forged-slice
}
//@ forgotten : Arena 'r ptr -> View 'r ptr -> usize -> unit
void forgotten(Arena *arena, View *v, usize n) {
    MakeTables(v->nodes, n) {                        // expect: forged-slice
        MakeTable(arena, v->box);
    }
}
//@ sometimes : Arena 'r ptr -> View 'r ptr -> usize -> b32 -> unit
void sometimes(Arena *arena, View *v, usize n, b32 yes) {
    MakeTables(v->nodes, n) {                        // expect: forged-slice
        MakeTable(arena, v->box);
        if (yes)
            MakeTable(arena, v->changed);
    }
}
//@ of_another : Arena 'r ptr -> View 'r ptr -> View 'r ptr -> usize -> unit
void of_another(Arena *arena, View *v, View *u, usize n) {
    MakeTables(v->nodes, n) {                        // expect: forged-slice
        MakeTable(arena, v->box);
        MakeTable(arena, u->changed);                // expect: forged-slice
    }
}
//@ wrong_count : Arena 'r ptr -> View 'r ptr -> usize -> unit
void wrong_count(Arena *arena, View *v, usize n) {
    MakeTables(v->edges, n) {                        // expect: forged-slice
        MakeTable(arena, v->box);                    // expect: forged-slice
    }
}
//@ by_hand : Arena 'r ptr -> View 'r ptr -> usize -> unit
void by_hand(Arena *arena, View *v, usize n) {
    MakeTables(v->nodes, n) {
        MakeTable(arena, v->box);
        MakeTable(arena, v->changed);
        v->nodes = 9;                                // expect: forged-slice
    }
}
//@ maps : Arena 'r ptr -> u32
u32 maps(Arena *arena) {
    HashMap m = { .arena = arena, .most = 5 };
    HashMap forged = { .arena = arena, .count = 5 }; // expect: forged-slice
    m.count = 3;                                     // expect: forged-slice
    return m.count + forged.count;
}
