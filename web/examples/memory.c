#include <cbelt.h>

typedef struct { Arena *arena; String8 title; } Doc;
void show(String8 s);

Doc *doc_open(String8 title) {
    Arena *arena = ArenaAlloc(1 << 20);
    Doc *d = PushStruct(arena, Doc);
    d->arena = arena;
    d->title = Str8Copy(arena, title);
    return d;
}
void doc_close(Doc *d) {
    ArenaRelease(d->arena);
}
void doc_reload(Doc *d, String8 title);

void late(void) {
    Doc *d = doc_open(Str8Lit("notes"));
    String8 title = d->title;
    doc_close(d);
    show(title);       // expect: region
}
void stale(Doc *d) {
    String8 title = d->title;
    doc_reload(d, Str8Lit("again"));
    show(title);       // expect: region
}
void quiet(Doc *d) {
    doc_reload(d, Str8Lit("again"));    // expect: region
}

typedef struct Node Node;
struct Node { Node *next; i32 value; };
typedef struct { Node *head; } List;

i32 pop(List *l) {
    Node *n = l->head;
    if (!n)
        return 0;
    i32 value = n->value;
    l->head = n->next;
    HeapRelease(n);
    return value;
}
void pop_early(List *l) {
    Node *n = l->head;
    if (!n)
        return;
    l->head = 0;
    HeapRelease(n);       // expect: own
}
void pop_leaky(List *l) {
    Node *n = l->head;
    if (!n)
        return;
    l->head = n->next;
}                      // expect: own

CBELT_SLICE(IntSlice, i32);
CBELT_HEAP_ARRAY(Ints, IntSlice, i32);
void look(i32 const *n);

void grows(void) {
    Ints a = { 0 };
    IntsPush(&a, 5);
    i32 *first = &a.v[0];
    IntsPush(&a, 6);
    look(first);       // expect: region
    IntsRelease(&a);
}
