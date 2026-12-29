/* a number that may be none is tested first: marked as in tests/lint/bad.c */
#include <cbelt.h>
#include <cbelt_lib.h>
#define NODE_NONE 0xffffffffu
//@ kind thing = node | file
//@ newtype Ix ('t : thing) = u32 none 0xffffffff
//@ newtype Fd = int none -1
//@ newtype Slot = u32 none 0
//@ newtype Count = u32
typedef struct {
    u32 parent, root;
    u32 n;
} Node;
//@ type Node
//@ Node.parent : Ix node option
//@ Node.root : Ix node
Slice(Nodes, Node);
//@ type Nodes ('r : region)
typedef struct {
    Node *nodes;
    u32 *order, *all;
    u32 count;
} Index;
//@ type Index ('r : region)
//@ Index.nodes : Node ptr 'r by Ix node
//@ Index.order : Ix node option ptr 'r
//@ Index.all : Ix node ptr 'r
//@ find : Index 'r ptr -> u32 -> Ix node option
u32 find(Index *ix, u32 n);
#define CBELT_UNSAFE "the table is as long as count"
//@ node_of : Index 'r ptr -> Ix node -> Node ptr 'r
Node *node_of(Index *ix, u32 i) {
    return &ix->nodes[i];
}
//@ item : u32 const ptr -> u32 -> u32
u32 item(u32 const *v, u32 i) {
    return v[i];
}
#undef CBELT_UNSAFE
//@ up : Index 'r ptr -> Ix node -> Ix node option
u32 up(Index *ix, u32 i) {
    return node_of(ix, i)->parent;
}
//@ fine : Index 'r ptr -> Ix node -> b32 -> u32
u32 fine(Index *ix, u32 from, b32 yes) {
    u32 a = find(ix, 1), sum = 0;
    if (a == NODE_NONE)
        return 0;
    sum += node_of(ix, a)->n;
    u32 b = find(ix, 2);
    if (b != NODE_NONE && node_of(ix, b)->n)
        sum++;
    sum += b == NODE_NONE ? 0 : node_of(ix, b)->n;
    if (b < ix->count)
        sum += node_of(ix, b)->n;
    if (b >= ix->count || node_of(ix, b)->n)
        sum++;
    for (u32 at = from; at != NODE_NONE; at = node_of(ix, at)->parent)
        sum += node_of(ix, at)->n;
    u32 best = NODE_NONE;
    for (u32 i = 0; i < ix->count; i++)
        if (best == NODE_NONE || node_of(ix, best)->n < node_of(ix, i)->n)
            best = i;
    if (best == NODE_NONE)
        best = from;
    sum += node_of(ix, best)->n;
    u32 c = yes ? find(ix, 3) : NODE_NONE;
    b32 ok = c != NODE_NONE;
    if (ok)
        sum += node_of(ix, c)->n;
    u32 d;
    if ((d = find(ix, 4)) != NODE_NONE)
        sum += node_of(ix, d)->n;
    u32 e = find(ix, 5);
    if (e == from)
        sum += node_of(ix, e)->n;
    return sum + (find(ix, 6) == find(ix, 7));
}
//@ wrong : Index 'r ptr -> Ix node -> u32
u32 wrong(Index *ix, u32 from) {
    u32 a = find(ix, 1);
    u32 sum = node_of(ix, a)->n;             // expect: option
    sum += node_of(ix, find(ix, 2))->n;      // expect: option
    u32 b = find(ix, 3);
    if (b == NODE_NONE)
        sum += node_of(ix, b)->n;            // expect: option
    u32 c = node_of(ix, from)->parent;
    if (c != 0)
        sum += node_of(ix, c)->n;            // expect: option
    sum += node_of(ix, NODE_NONE)->n;        // expect: option
    u32 d = find(ix, 4);
    u32 next = d + 1;                        // expect: option
    u32 e = find(ix, 5);
    e++;                                     // expect: option
    for (u32 at = from;; at = node_of(ix, at)->parent)
        if (node_of(ix, at)->n)              // expect: option
            break;
    return sum + (next == e);
}
//@ top : Index 'r ptr -> Ix node
u32 top(Index *ix) {
    return find(ix, 0);                      // expect: option
}
//@ put : Index 'r ptr -> Node ptr -> unit
void put(Index *ix, Node *n) {
    n->parent = find(ix, 1);
    n->parent = NODE_NONE;
    n->root = find(ix, 1);                   // expect: option
    n->root = NODE_NONE;                     // expect: option
    Node m = { .parent = NODE_NONE, .root = NODE_NONE }; // expect: option
    Node k = { find(ix, 2), find(ix, 3), 0 }; // expect: option
    *n = m.n ? m : k;
}
//@ out : Index 'r ptr -> Ix node option ptr -> b32
b32 out(Index *ix, u32 *at) {
    *at = find(ix, 1);
    return *at != NODE_NONE;
}
//@ given_back : Index 'r ptr -> u32
u32 given_back(Index *ix) {
    u32 at = 0;
    out(ix, &at);
    u32 sum = node_of(ix, at)->n;            // expect: option
    if (out(ix, &at) && at != NODE_NONE)
        sum += node_of(ix, at)->n;
    return sum;
}
//@ sum_all : Ix node const ptr -> u32 -> u32
u32 sum_all(u32 const *v, u32 n);
//@ sum_some : Ix node option const ptr -> u32 -> u32
u32 sum_some(u32 const *v, u32 n);
//@ lists : Index 'r ptr -> u32
u32 lists(Index *ix) {
    u32 n = sum_all(ix->all, ix->count) + sum_some(ix->all, ix->count) + sum_some(ix->order, ix->count);
    return n + sum_all(ix->order, ix->count); // expect: brand
}
//@ open_it : char const ptr -> Fd option
int open_it(char const *path);
//@ read_it : Fd -> u32
u32 read_it(int fd);
//@ files : char const ptr -> u32
u32 files(char const *path) {
    int fd = open_it(path);
    if (fd < 0)
        return 0;
    u32 n = read_it(fd);
    int two = open_it(path);
    n += two >= 0 ? read_it(two) : 0;
    if (two == -1)
        return n;
    n += read_it(two);
    int three = open_it(path);
    if (three > 100)
        n += read_it(three);
    if (three)
        n += read_it(three);                 // expect: option
    return n;
}
//@ slot_of : u32 -> Slot option
u32 slot_of(u32 n);
//@ use_slot : Slot -> u32
u32 use_slot(u32 slot);
//@ slots : u32 -> u32
u32 slots(u32 n) {
    u32 s = slot_of(n);
    if (!s)
        return 0;
    u32 t = slot_of(n + 1);
    return use_slot(s) + (t ? use_slot(t) : 0) + use_slot(slot_of(2)); // expect: option
}
/* nothing says which value is none */
// next line, expect: kind
//@ how_many : u32 -> Count option
u32 how_many(u32 n);
// next line, expect: kind
//@ name_of : u32 -> String8 static option
String8 name_of(u32 n);
/* one that is own is given up, but for the one that means none */
//@ open_own : char const ptr -> own Fd option
int open_own(char const *path);
//@ close_own : own Fd -> unit
void close_own(int fd);
//@ close_any : own Fd option -> unit
void close_any(int fd);
//@ read_first : char const ptr -> own Fd option
int read_first(char const *path) {
    int fd = open_own(path);
    if (fd < 0)
        return -1;
    if (read_it(fd) == 0) {
        close_own(fd);
        return -1;
    }
    close_any(-1);
    close_any(open_own(path));
    return fd;
}
//@ leaves_it : char const ptr -> u32
u32 leaves_it(char const *path) {
    int fd = open_own(path);
    if (fd == -1)
        return 0;
    return read_it(fd); // expect: own
}
//@ closes_twice : char const ptr -> unit
void closes_twice(char const *path) {
    int fd = open_own(path);
    if (fd < 0)
        return;
    close_own(fd);
    close_own(fd); // expect: own
}
/* an array of numbers: what is pushed on it */
Slice(Ids, u32);
//@ type Ids ('r : region)
GrowingArray(IdArray, Ids, u32);
GrowingArray(MaybeArray, Ids, u32);
//@ type IdArray ('r : region)
//@ IdArray.v : Ix node ptr 'r
//@ type MaybeArray ('r : region)
//@ MaybeArray.v : Ix node option ptr 'r
//@ pushed : Arena 'a ptr 'a -> Index 'r ptr -> u32
u32 pushed(Arena *arena, Index *ix) {
    IdArray ids = { 0 };
    MaybeArray maybe = { 0 };
    u32 at = find(ix, 1);
    IdArrayPush(arena, &ids, at);            // expect: option
    IdArrayPush(arena, &ids, NODE_NONE);     // expect: option
    MaybeArrayPush(arena, &maybe, NODE_NONE);
    MaybeArrayPush(arena, &maybe, find(ix, 2));
    u32 b = find(ix, 3);
    if (b != NODE_NONE)
        IdArrayPush(arena, &ids, b);
    *IdArrayPushInPlace(arena, &ids) = find(ix, 4); // expect: option
    *MaybeArrayPushInPlace(arena, &maybe) = find(ix, 4);
    u32 sum = node_of(ix, ids.v[0])->n;
    sum += node_of(ix, maybe.v[0])->n;       // expect: option
    u32 c = maybe.v[1];
    return c == NODE_NONE ? sum : sum + node_of(ix, c)->n;
}
HeapArray(HeapIds, Ids, u32);
//@ type HeapIds ('r : region)
//@ HeapIds.v : own Ix node ptr 'r option
//@ pushed_heap : Index 'r ptr -> usize
usize pushed_heap(Index *ix) {
    HeapIds ids = { 0 };
    u32 at = find(ix, 1);
    HeapIdsPush(&ids, at);                   // expect: option
    HeapIdsPush(&ids, at);
    usize n = ids.count;
    HeapIdsRelease(&ids);
    return n;
}
