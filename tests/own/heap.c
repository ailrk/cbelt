/* what is on the heap, one by one: marked as in tests/lint/bad.c */
#include <cbelt.h>
#include <cbelt_lib.h>
typedef struct Node Node;
struct Node {
    Node *next;
    i32 value;
};
//@ heap type Node ('r : region)
//@ Node.next : own Node 'r ptr 'r option
typedef struct { Node *head; u32 count; } List;
//@ type List ('r : region)
//@ List.head : own Node 'r ptr 'r option
//@ see : i32 const ptr -> unit
void see(i32 const *n);

//@ alone : b32 -> unit
void alone(b32 early) {
    i32 *n = HeapNew(i32);
    *n = 5;
    if (early)
        return;                           // expect: own
    see(n);
    HeapRelease(n);
    see(n);                               // expect: own
    HeapRelease(n);                          // expect: own
    HeapNew(i32);                         // expect: own
}
//@ alias : unit -> unit
void alias(void) {
    i32 *n = HeapNew(i32);
    i32 const *looks = n;
    HeapRelease(n);
    see(looks);                           // expect: region
}
//@ gives : i32 -> own Node 's ptr 's
Node *gives(i32 value) {
    Node *n = HeapNew(Node);
    n->value = value;
    return n;
}
//@ push : List 'r ptr -> i32 -> unit
void push(List *l, i32 value) {
    Node *n = HeapNew(Node);
    n->value = value;
    n->next = l->head;
    l->head = n;
    l->count++;
}
//@ push_loses : List 'r ptr -> i32 -> unit
void push_loses(List *l, i32 value) {
    Node *n = gives(value);
    l->head = n;                          // expect: own
}
//@ push_given : List 'r ptr -> i32 -> unit
void push_given(List *l, i32 value) {
    Node *n = gives(value);               // nothing says that its next is 0
    n->next = l->head;                    // expect: own
    l->head = n;
}
//@ pop : clears List 'r ptr -> i32
i32 pop(List *l) {
    Node *n = l->head;
    if (!n)
        return 0;
    i32 value = n->value;
    l->head = n->next;
    HeapRelease(n);
    return value;
}
//@ pop_loses : clears List 'r ptr -> unit
void pop_loses(List *l) {
    Node *n = l->head;
    if (!n)
        return;
    l->head = 0;
    HeapRelease(n);                          // expect: own
}
//@ pop_dangles : clears List 'r ptr -> unit
void pop_dangles(List *l) {
    Node *n = l->head;
    if (n && !n->next)
        HeapRelease(n);
} // expect: own
//@ pop_silent : List 'r ptr -> unit
void pop_silent(List *l) {
    Node *n = l->head;
    if (!n)
        return;
    l->head = n->next;
    HeapRelease(n);                          // expect: region
}
//@ sum : List 'r ptr -> i32
i32 sum(List *l) {
    i32 all = 0;
    for (Node *n = l->head; n; n = n->next)
        all += n->value;
    return all;
}
//@ list_free : own Node 'r ptr option -> unit
void list_free(Node *n) {
    while (n) {
        Node *next = n->next;
        n->next = 0;
        HeapRelease(n);
        n = next;
    }
}
//@ list_free_late : own Node 'r ptr option -> unit
void list_free_late(Node *n) {
    while (n) {
        HeapRelease(n);                      // expect: own
        n = n->next;                      // expect: own
    }
}
//@ remove_second : clears List 'r ptr -> unit
void remove_second(List *l) {
    Node *first = l->head;
    if (!first)
        return;
    Node *n = first->next;
    if (!n)
        return;
    first->next = n->next;
    HeapRelease(n);
    see(&first->value);
}
typedef struct Tree Tree;
struct Tree {
    Tree *left, *right;
    i32 value;
};
//@ heap type Tree ('r : region)
//@ Tree.left : own Tree 'r ptr 'r option
//@ Tree.right : own Tree 'r ptr 'r option
//@ tree_free : own Tree 'r ptr option -> unit
void tree_free(Tree *t) {
    if (!t)
        return;
    tree_free(t->left);
    tree_free(t->right);
    HeapRelease(t);
}
//@ tree_half : own Tree 'r ptr option -> unit
void tree_half(Tree *t) {
    if (!t)
        return;
    tree_free(t->left);
    HeapRelease(t);                          // expect: own
}
//@ two : i32 -> own Tree 's ptr 's
Tree *two(i32 value) {
    Tree *t = HeapNew(Tree);
    t->left = HeapNew(Tree);
    t->right = HeapNew(Tree);
    t->left->value = value;
    return t;
}
CBELT_SLICE(IntSlice, i32);
//@ type IntSlice ('r : region)
CBELT_HEAP_ARRAY(Ints, IntSlice, i32);
//@ type Ints ('r : region)
//@ Ints.v : own i32 ptr 'r option
//@ array : b32 -> i32
i32 array(b32 early) {
    Ints a = { 0 };
    for (i32 i = 0; i < 100; i++)
        IntsPush(&a, i);
    if (early)
        return 0;                         // expect: own
    IntsPush(&a, 1);
    i32 *first = &a.v[0];
    see(first);
    IntsPush(&a, 1);
    see(first);                           // expect: region
    IntSlice s = IntsView(a);
    i32 last = s.v[s.count - 1];
    IntsRelease(&a);
    return last + s.v[0];                 // expect: region
}
typedef struct { Ints ids; } Holder;
//@ type Holder ('r : region)
//@ Holder.ids : own Ints 'r
//@ hold : clears Holder 'r ptr -> i32 -> unit
void hold(Holder *h, i32 id) {
    IntsPush(&h->ids, id);
}
//@ hold_silent : Holder 'r ptr -> i32 -> unit
void hold_silent(Holder *h, i32 id) {
    IntsPush(&h->ids, id);              // expect: region
}
CBELT_HEAP_ARRAY(Unsaid, IntSlice, i32);
//@ type Unsaid ('r : region)
//@ unsaid : unit -> unit
void unsaid(void) {
    Unsaid a = { 0 };
    UnsaidPush(&a, 1);                  // expect: own
}
//@ pop_leaks : clears List 'r ptr -> i32
i32 pop_leaks(List *l) {
    Node *n = l->head;
    if (!n)
        return 0;
    i32 value = n->value;
    l->head = n->next;
    return value;                         // expect: own
}
//@ pop_forgets : clears List 'r ptr -> unit
void pop_forgets(List *l) {
    Node *n = l->head;
    if (!n)
        return;
    l->head = 0;
} // expect: own
//@ second : clears List 'r ptr -> unit
void second(List *l) {
    Node *first = l->head;
    if (!first)
        return;
    Node *n = first->next;
    first->next = n->next;                // expect: option
    HeapRelease(n);
}

CBELT_ARRAY(OnArena, IntSlice, i32);
//@ type OnArena ('r : region)
//@ arena_push_stays : Arena 'r ptr -> i32
i32 arena_push_stays(Arena *arena) {
    OnArena a = { 0 };
    OnArenaPush(arena, &a, 1);
    i32 *first = &a.v[0];
    OnArenaPush(arena, &a, 2); // it may move, but the old place is still there
    return *first;
}
