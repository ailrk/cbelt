# The rules of cbelt C

Status: a draft. `cbelt lint` checks most of them; what it can't see is at the
end. The language stays plain C: these rules only take things away.

    cbelt lint src/*.c -- -std=c11 -Isrc      # after --: the compiler's arguments

The examples are from a version control program. A `commit` is a saved state, a `tree` is the
list of its files, and each is found by its `Hash`.

## Which files

A `.c` or `.h` file is held to the rules if it includes `<cbelt.h>` itself.
Getting it through another header doesn't count.

    #define CBELT_UNSAFE "why this is fine"
    ...
    #undef CBELT_UNSAFE

lets what stands between break the rules. A `.c` file may leave out the
`#undef`: it then lasts to the end. A header may not: the next file's `#define`
would clash with it.

Unsafe lets a function's body pass, not its signature: an unsafe function still
says what it promises.

## Signatures

    //@ Repo_ReadCommit : Arena 'r ptr -> Repo ptr -> Hash commit -> Commit 'r
    Commit Repo_ReadCommit(Arena *arena, Repo *r, Hash id);

**Every function has one**: `static`, unsafe, and those of another library that
safe code calls. Only `main` has none, and what `Slice` and `GrowingArray`
make. A function that is only right if the caller keeps to something C can't
say is `unsafe`: it has its signature, and safe code can't call it.

    //@ unsafe Str8Range : u8 ptr -> u8 ptr -> String8 'r

It may stand anywhere in a file that includes `<cbelt.h>`, so a function of
another library can be given one, too. A line that begins with `->` or `where`, or
follows one that ends in `->`, goes on with it.

| Written | In C |
|---|---|
| `T ptr`, `T const ptr`, `T ptr 'r` | `T *`, `T const *`, `T *` |
| `'a ptr`, or `T ptr` where more is known | `void *` |
| `unit` | `void`, or no parameters |
| `(A -> B)` | a pointer to a function |
| `A -> ... -> B` | variadic |
| `Hash commit`, `Commit 'r`, `T ptr option`, `where ...` | nothing: these are for the checker |

The same can stand in a file of its own, so that the code has no annotations in
it: `X.cbelt` beside `X.h` or `X.c`, for the functions of both. There the `//@`
is left out, and `//` begins a comment. The header needn't include `<cbelt.h>`.
A signature of what an `#if` left out of this build is no mistake, one of what is
nowhere is.

    Repo_ReadCommit : Arena 'r ptr -> Repo ptr -> Hash commit -> Commit 'r

With what is for the checker taken off, it must be exactly the function's C
type, or lint says so. 

## Kinds, types and fields

    kind object = commit | tree | manifest | chunk | node
    kind hash = object | content
    kind thing = node | string

    type Hash ('k : hash)
    type String8 ('r : region)
    newtype Ix ('t : thing) = u32

    Commit.tree : Hash tree
    Commit.message : String8 'r
    Edge.src : Ix node

- `kind` names a closed set of brands. A kind in another is a group: `Hash object`
  is an object, and nothing more is said of which. `region` is a kind of its own,
  built in.
- `type` says what a C type takes. A signature that uses the type gives it just
  as many arguments, each of its kind.
- `newtype` gives a number a meaning. In the C it stays a `u32`.
  Where the C counts one thing in both, it says both: `newtype At ('t : thing) = int | u32`.
  `newtype Ix ('t : thing) = u32 none 0xffffffff` names the number that is none of them,
  for `Ix node option` (see "What may be 0").
- `STRUCT.FIELD : TYPE` is a field's type; the `'r` in it is the struct's. Every
  field with a brand in it has one. What `Slice` and `GrowingArray` make
  needs only its `type`, with the parameters of what it holds.
- `STRUCT.FIELD : TYPE by Ix node` says of a table what it is indexed by:
  `Index.nodes : Node 'r ptr 'r by Ix node`. A number that means something else is
  no index of it; one without a meaning (a counter, a middle worked out) may be.
- `FUNCTION.LOCAL : TYPE` is a local variable's. It is hardly needed: see below.

**Constants.** `Obj_Commit : ObjKind commit` gives an enum's constant a type. Each
constant of an enum that takes a brand has one. So `Store_Put : ... ObjKind 'k ->
... -> Hash 'k` gives back what it is asked for.

**Tags.** Of some structs only a field of theirs knows what they hold:

    type TreeEntry (?'k : object) ('r : region)
    TreeEntry.kind : EntryKind 'k
    TreeEntry.id   : Hash 'k

`?'k` is some brand; who writes `TreeEntry 'r` doesn't give it. After
`e->kind == Entry_Dir` has been asked, `e->id` is a `Hash tree`: in that branch,
after `&&`, and after an `if` that leaves otherwise. In the other branch it is
what the other constants leave. It is forgotten when `e`, its tag or an index in
it is written to, or `e` is given to a function that could write to it. A struct
made with `{ Entry_Dir, id }` must have the two agree; set one by one, they are
not held against each other.

A `'k` that only a result has (`eat_hash : ... -> Hash 'k`) is a claim: it is
whatever who calls takes it for. That is for reading what text or bytes say.

**What goes where.** A `Hash commit` may be used as a `Hash object`, and as a
`Hash any`, which is every brand of any kind; not the other way round. Behind a
pointer only if it is to `const`: something else might be written there.

- `'k` in a signature is one brand all through it: `same : Hash 'k -> Hash 'k -> b32`
  takes two commits, not a commit and a tree. `Hash ('k : object)` keeps it to a
  group. In the function itself, its own `'k` is some brand under that group.
- A local has one brand in all of its function: the smallest that holds all that
  is put in it, wherever that is. One that gets a commit and a tree is an object.
- In unsafe code nothing is asked, and nothing learned.

**Numbers** (`n`, `m`: `Ix node`):

| | |
|---|---|
| `n` where a `u32` is wanted | fine: it forgets what it means |
| a `u32` where an `Ix node` is wanted | wrong |
| a constant, or a local only made of constants (`i = 0; i++`) | may be any number |
| `n + 1`, `n - 1`, `n + x` | an `Ix node` |
| `n - m` | a plain number |
| `n + m`, `n - id` | wrong |
| `n * 2` and the rest | a plain number |
| `n == m`, `n < x` | fine; `n == id` is wrong |

Words with a meaning: `heap`, `clears`, `by`, `locks`, `unlocks`, `locked`, `under`, `static`, `scratch`, `kind`, `type`, `newtype`, `unsafe`, `where`, `ptr`, `const`,
`option`, `none`, `own`, `unit`, `never`, `struct`, `enum`, `region`, `any`.

## Functions handed on

    OS_ParallelRun : u32 -> ('a ptr -> unit) -> 'a ptr -> unit where 'a != scratch
    reach_worker   : ReachCtx 'r 's ptr -> unit

Both take a `void *` in C. The signature says more: whatever `'a` is, `fn` and
`ctx` agree on it. So a worker is given its own context, and in the worker the
cast `(ReachCtx *)ctx` is no guess, and needs no unsafe.

**A function makes things in the arenas it is handed, and in no others**, but for
static ones and scratch of its own. An arena is handed to it in an argument, in a
struct, in a struct in that, or in what `ctx` is. So the signature needn't say
what a function does: while a scope is open, a call is wrong if an arena anywhere
in its arguments may lie under that scope. Of `fn(ctx)`, where `'a` is not known,
it must be taken that there is one.

`where 'a != scratch`: no arena in what `'a` is may be scratch. Then `fn(ctx)` is
fine, and who calls has to see to it.

A bare `'a ptr`, and no function with it (`WorkStack_Push`), is only copied or
kept: nothing is made there.

## What safe code does not do

| Not | But |
|---|---|
| `malloc`, `calloc`, `realloc`, `free`, `alloca` | arenas, `ScratchGet`, `HeapNew`, `HeapArray` |
| `p[i]`, `*(p + i)`, `p++` on a bare pointer | `s.v[i]` on a slice, `s.str[i]` on a `String8` |
| setting `v` and `count`, or `str` and `size`, by hand | `NameMake`, `NameSub`, `NamePush`, `Str8Prefix` and the like |
| `Str8(p, n)`, `Str8Range` | `Str8Lit`, `Str8F`, `Str8Copy`, slicing |
| casts between pointer types, or of a number to a pointer | a function of the library |
| `union` | a struct with a tag, for now |
| `memcpy`, `strcpy`, `sprintf` and their like | `Str8Copy`, `Str8F` |
| `PushArrayNoZero`, `NameMakeNoZero` of what has a pointer in it | the same without `NoZero` |
| `goto`, `setjmp`, `longjmp` | `return`, a helper function |

Indexing an array whose size is in its type (`u32 a[16]`) is fine.

With the bounds flags the count has to be raised before the item is written: `v[n++] = x`,
and not `v[n] = x; n++`. A field that is `COUNTED` stands after its count; Clang takes the
other order only with `-fexperimental-late-parse-attributes`.

**Several arrays with one count.** The bounds check goes by the count alone, so all arrays
that have it must be as long as it says. `MakeCounted` would change it for the others, and is
refused. They are made together:

    struct { u32 nodes; Box *box COUNTED(nodes); u8 *changed COUNTED(nodes); } *v;

    MakeTables(v->nodes, n) {
        MakeTable(arena, v->box);
        MakeTable(arena, v->changed);
    }

Until the end of the block the count is 0. Lint wants each of them in the block itself, not
under an `if`. `RemakeTable(arena, v->changed, v->nodes)` makes one anew, with as many as
there are. `SetTable(v->box, boxes)`, in the block, takes a slice there is; one that is
shorter than the count ends the program.

**Text in a buffer of fixed size**, `u8 id[300]; u32 id_len;`:

    s = Str8Prefix(s, sizeof(p->id));                      // what doesn't fit is cut off
    Str8Put(Str8Of(p->id), 0, s);
    p->id_len = (u32)s.size;

    String8 id = Str8Prefix(Str8Of(p->id), p->id_len);     // and read again

**Hash maps.** `HashMapFind` and `HashMapAdd` give a pointer to the value that may be 0, so
it is tested first (option):

    u64 *at = Str8HashMapFind(&ix->by_name, name);
    return at ? node_of(*at) : NODE_NONE;

What comes out is a plain number. If it is an `Ix node`, one small unsafe function says so:
`node_of : u64 -> Ix node`. The pointer is good until the next `Add` to that map; nothing
reports it if it is used after that.

A `.c` file that is included into another is checked with it, if it includes `<cbelt.h>`
itself.

A context that may be 0 is `'a ptr option`, in the function that hands it on and in the
callback.

## What is own

    ScratchGet : Arena 'c ptr ptr -> u32 -> own ArenaTemp 's
    ArenaTempEnd : own ArenaTemp 'r -> unit

`own` in a result: whoever calls has it now, and must give it up. In a
parameter: the call takes it. So on each way through a function, what a local
variable owns is given up once, and the variable is not used after. It is given
up to a parameter that is `own`, to another variable, or by `return` if the
result is `own`. A parameter without `own` only borrows it.

Where ways meet, what is true on one of them only is a mistake: "may have been
given up already". A release under the same `if` as the get is not understood;
write one `if` around both. Unsafe code is followed, too, and nothing is said of it.

`never` is the result of a function that doesn't come back (`OS_Die`): what is
owned there needs no release.

**Arenas, and structs that own.**

    ArenaAlloc   : usize -> own Arena 's ptr 's
    ArenaForever : usize -> Arena static ptr static
    ArenaRelease : own Arena 'r ptr -> unit

What `ArenaAlloc` gives is released, or goes to something that owns it. An arena
that is to last as long as the program is `ArenaForever`'s. A field may be own:

    type Index ('r : region)
    Index.arena : own Arena 'r ptr 'r
    Index.out   : own Out 'r                    // Out.arena is own, too
    Index.cache : own Arena 'r ptr 'r option    // or 0

    Idx_Make    : unit -> own Index 's ptr 's
    Idx_Release : own Index 'r ptr -> unit

- Who owns the struct owns each such field: `Idx_Release` has to release them all,
  and `Idx_Make` to fill them, but for an `option`.
- To put something own in such a field gives it away. The variable it was in may
  still be looked at. What was in the field before must be given up first.
- `x = p->f` only looks at it. If `p->f` is then set to 0, `x` owns it.
- In a struct that is somebody else's (`Index 'r ptr`, without `own`) each field is
  full when the function begins, and must be when it ends.
- An `option` is held or not: `if (p->f)` and `if (!p->f)` tell.
- A struct may be made with an arena that isn't its own, `Out o = { .arena = a }`.
  It then owns nothing, and need not be given up.

**The heap.** For what ends by itself, and not with an arena:

    heap type Node ('r : region)
    Node.next : own Node 'r ptr 'r option
    List.head : own Node 'r ptr 'r option

    Node *n = HeapNew(Node);          // zeroed
    HeapRelease(n);

- A thing on the heap has one owner, a variable or a field that is `own`. A `heap type`
  is itself on the heap whenever it is owned, besides what its fields own. So before
  `HeapRelease(n)` each of those is to be empty, given up or moved elsewhere.
- `l->head = n->next` moves the rest of the list, and `n`, which came from `l->head`, is
  on its own then. Two variables that each own something have two things: `next` is
  good when `n` is freed. What only looks at something in the same `'r` is not.
- `T const *` only looks, and never owns.
- What needs `clears` of an arena needs it here: a function that frees something out of
  a struct it was given says so.

`HeapArray(Ints, IntSlice, i32)` makes an array that grows on the heap, with
`Ints.v : own i32 ptr 'r option`. `IntsPush(&a, x)` may move it, so pointers into it
are dead after that.

Not followed, and refused: an owner in an array (`v[i]`), a place reached by `T **`, and
what has more than one owner. That is for an arena, or for unsafe code.

**What may be 0.** `T ptr option` may be 0, and any other pointer may not:

    Item_Find : Item 'r ptr 'r option -> u32 -> Item 'r ptr 'r option

An option is tested before it is used, given to a parameter that isn't one, or
returned as a result that isn't: `if (p)`, `if (!p) return`, `p && p->n`,
`p ? p->n : 0`, `while (p)`. So is a field that is one. What is known of a field is
forgotten when it is written to, or the struct is given to a function that could.
A variable starts as what is put in it. A field that isn't declared an option is
taken to be there; that something puts 0 in it is not seen.

Another variable may say it, too. After `n = p ? p->count : 0`, `ok = p != 0` or
`q = p ? next(p) : 0`, `p` is there wherever `n`, `ok` or `q` isn't 0: after `if (n)`, and in
`for (u32 i = 0; i < n; i++)` if the numbers are unsigned. Both have to be local variables
that nobody has the address of. It ends when either is written to, `n--` included, and where
ways meet it has to be so on each. That a function sets `*found` only if it returns something
is not understood.

**A number that may be none.**

    newtype Ix ('t : thing) = u32 none 0xffffffff
    newtype Fd = int none -1

    Idx_Find : Index 'r ptr -> String8 'a -> Ix node option
    Node.parent : Ix node option
    Fd_Open : char const ptr -> own Fd option

`none` is followed by a number, decimal or `0x...`. Only a pointer, a function or a newtype
with a none can be an `option`. Such a number is tested before it is an index, is counted
with (`n + 1`, `n++`), is given to a parameter or put in a field or item that isn't an
option, or is returned as a result that isn't. As a plain number (`u32`) it may go anywhere.

A test compares it with none (`n != NODE_NONE`), or in a way that none wouldn't pass:
`fd >= 0`, `n < count` if none is the greatest `u32`, `n == m` if `m` is there. If none is 0,
`if (n)` will do. What is in an array is not known by its place: put `v[i]` in a variable
and test that. That none is pushed onto a `GrowingArray` of numbers that aren't options is
not seen.

**What a function empties, it says.**

    ArenaClear   : clears Arena 'r ptr -> unit
    Remote_Again : clears Remote 'r ptr -> b32

After a call all that points into `'r` is dead, and the arena or struct itself is
still good. If it has several places, only those end that it owns: `clears Table 'v 'k
'r ptr` leaves the values in `'v` alone, since no field that is `own` points there. The
same goes for giving it up. After `Code_Close(st->p)` a `p` of the same type in the same `'r` is dead, too,
as it may be the same one, but not one that came from another field (`p = st->before`).
A function that clears or releases something in a `'r` it was given must
say `clears` (or `own`) itself. A scratch arena can't be cleared, others use it, too;
nor what is `static`.

## Locks

    SpinLock    : locks u32 ptr -> unit
    SpinUnlock  : unlocks u32 ptr -> unit
    wtable_add  : locked PackState ptr -> Hash ('k : object) -> WEntry ptr static
    Repo.dur    : HashArray object static under dur_lock

- `locks`: after the call it is held. It must not be held before.
- `unlocks`: it is held, and given back.
- `locked`: who calls holds a lock that is in it, or is it.
- `under`: the field is touched only while the lock beside it is held. A struct
  that is the function's own variable is nobody else's yet, and free.

A lock is known by how it is written, `r->packs.lock`; `.` and `->` are alike. By
another name it is another lock. On each way through a function each lock is
given back, or the signature says otherwise. The function itself is held to these
words, too: one that `locks` has locked it on each way out. That two threads take two locks in
two orders is not seen.

## Where things live

    type Arena (+'r : region)
    Str8Copy  : Arena 'r ptr -> String8 'a -> String8 'r
    Str8CStr  : Arena 'r ptr -> String8 'a -> char ptr 'r
    ScratchGet : Arena 'c ptr ptr -> u32 -> own ArenaTemp 's
        where 's != 'c, 's = scratch

A region is a place that ends as a whole. `String8 'r` points into `'r`, and
`char ptr 'r`, too: what comes after `ptr` is where the pointer points.

- **A result that is `own` makes a new region**, and giving it up ends it. What
  points into it is dead then, until something new is put there. A plain value
  in a dead struct (`s.count`) may still be read.
- **Nothing goes where it would outlive its region**: not into the result, a
  struct, an array or a scope from before.
- **`static` never ends**: literals, globals, and what `ArenaForever` gives.
- **Each says where it points**: a field that is a pointer or holds one, and a
  result, if anything it was given lives somewhere. A `'r` that only the result
  has would come from nowhere: write `static`. A parameter's pointer needs no
  region if it is only looked at.
- What a function is given outlives it; of two of its regions nothing is known.
  `longer : String8 'a -> String8 'a -> String8 'a` may give back either.
- **While a scope is open**, nothing is made in an arena from before it, unless
  the two are known to be apart: `'s != 'c`, or the arena is static. So the arena
  of a result is given to `ScratchGet`. The later of two scopes is given up first.
- `where 'r != scratch`: such an arena must not be scratch. A caller's own `'r`
  must say the same. If it is so of every `View`, the type says it once, and with it each
  signature that takes one: `type View ('r : region) where 'r != scratch`.
- `(+'r : region)`: a type that only makes things there. An arena that lasts
  longer than wanted will do, behind a pointer, too.

A slice may have two regions, `type Strings ('s : region) ('r : region)`: where what
is in it points, and where the slice is.

If what is in it points to several places, say what the slice holds, as of a field:

    type te_params ('u : region) ('r : region)
    te_params.v : te_expr 'u 'r ptr 'r ptr 'r

`unit ptr 'r` is a `void *` of which only the place is said.

In what `Slice` and the like make of a type with more than two places, the same
name is the same place: `Entry ('v) ('k)`, `Entries ('v) ('k) ('r)`.

A struct may have more than one: `type ReachCtx ('r : region) ('s : region)`,
for what is in the arena and what points to the caller's variables.



## Open questions

- Most of libc has no signature, so safe code can't print yet: signatures for it,
  or wrappers in the library?

## What is enforced today

| Mistake | Caught by |
|---|---|
| the table above, missing or wrong signatures | `cbelt lint` |
| a brand where another is wanted | `cbelt lint`, outside unsafe |
| `s.v[i]` past `count` | `-fsanitize=bounds`, in any build |
| an array's size that wraps, an arena that is full | the library, always |
| no scratch arena free of the conflicts | the library, always |
| running from one arena object into the next | AddressSanitizer, up to a gap of 16 bytes |
| using scratch after its release, until it is pushed on again | AddressSanitizer |
| `u32 *p = s.v; p[i]` past `count`, inside the arena | nothing in a normal build |
| two slices of one array overlapping, data races, leaks onto a long-lived arena | nothing |
| something `own` not given up, or twice, or used after | `cbelt lint` |
| a pointer that may be 0, or a number that may be none (`option`), used without a test | `cbelt lint` |
| a lock not given back, taken twice, or a guarded field without it | `cbelt lint` |
| scratch used after its release, or kept where it outlives it | `cbelt lint` |
| two threads writing to one thing without a lock | nothing |
| an arena never released, or something in it used after | `cbelt lint` |
| a pointer kept in a struct, into an arena that ends or is cleared before it | `cbelt lint` if the two have another `'r`; else AddressSanitizer |
| a call through a function pointer, to a function without a signature | nothing |
| local variables read before they are set | the compiler's warnings, some of them |
