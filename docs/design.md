# cbelt: design

Status, 2026-12-27: library, linter and checker are built, and tried on eight files
of gyt and one of lopan. What the rules are is in `rules.md`; here is why, and what isn't there.

cbelt is a base library, a linter and an ML-style type checker for a disciplined
dialect of C. A project that uses it is still an ordinary C project: any compiler
with `counted_by` builds it with bounds checks, others without. Types live beside
the code in `.cbelt` files, and without the tools `cbelt.h` is just a library.

## Decided

- A file opts in with `#include <cbelt.h>`.
- `#define CBELT_UNSAFE` ... `#undef CBELT_UNSAFE` marks code the tools let pass.
  It skips bodies, never signatures.
- Signatures are complete: every function has one, `static` and unsafe ones, too.
  It is more to write, and it is what makes the rest worth something.
- Annotations stand in `X.cbelt` beside `X.h` or `X.c`, to keep the C clean.
  `//@` comments work, too. `COUNTED` and `CBELT_UNSAFE` stay in the code.
- Normal indexing syntax stays: `s.v[i]`, no accessor function.
- `CBELT_UNSAFE` holds a reason: `#define CBELT_UNSAFE "hot loop"`. Lint wants one.
  `-DCBELT_UNSAFE` is rejected.
- Only a file that includes `cbelt.h` itself is held to the rules, not one that gets
  it through another header. Unsafe ends with the file it is written in.
- Names that may clash (`internal`, `Min`, `Assert`) are in a header of their own,
  `cbelt_lib.h`.
- No refinement types: an index is checked when it runs.
- A feature is added if it catches a mistake we have seen, and the signature can
  still be read at a glance.
- The tools are in C, with libclang (`tool/`). What needs no libclang is itself
  safe cbelt C (`tool/sig.c`); the rest is unsafe, nearly all of it.
- gyt's port in `.cache/` is an experiment: nothing goes from it into gyt.

Proposed only: CI fails if unsafe lines rise without approval. Lint prints their
number; nothing compares it.

## How it is checked

| | |
|---|---|
| `tool/sig.c` | reads signatures |
| `tool/source.c` | finds them, and matches them with the C |
| `tool/lint.c` | banned operations, unsafe ranges, signatures against C types |
| `tool/kind.c` | kinds, types, fields, constants |
| `tool/brand.c`, `solve.c` | brands: all that flows into a local, solved at the end |
| `tool/region.c` | where a pointer may point |
| `tool/own.c` | walks each way of a function: what is held, dead, locked |

Each function is checked alone, against the signatures of what it calls. So a
wrong signature on an unsafe function is believed, and what follows from it, too.

## Bounds

Slices name the field that holds their length:

    typedef struct { usize count; u32 *v COUNTED(count); } U32Slice;

`COUNTED` wraps the `counted_by` attribute (nothing where it is missing). Build
with `-fsanitize=bounds -fsanitize-trap=bounds`. Tried with clang 23.1.4 and gcc
16.2.0 at -O2:

- `s.v[i]` and `s->v[i]` out of range trap.
- `u32 *p = s.v; p[i]` is not caught when it runs, so lint bans indexing a bare
  pointer.
- clang needs `count` declared before `v`; gcc takes either order. So `String8` is
  `{size, str}` here.
- The count must be raised before the element is written. `v[count++] = x` is
  fine; `v[count] = x; count++` traps. gyt had five such places, and only
  running it shows them.

ASan by itself does not see an overrun from one arena object into the next, so
under ASan cbelt's arenas poison what is not pushed and leave gaps of 16 bytes.
`ArenaPushPackedNoZero` leaves none, for arrays that grow in place.

## Memory

Arenas, scoped scratch, slices and growable arrays made by macro (`CBELT_SLICE`,
`CBELT_ARRAY`), a buffer of known size (`Buf`).
The heap, too, for what has one owner: `HeapNew`, `HeapFree`, `CBELT_HEAP_ARRAY`. Sizes
that wrap and arenas that are full die.

Not there: little-endian and hexadecimal numbers, buffers for reuse, pools with generational handles, hashing, interning, the OS layer,
Windows and wasm. gyt has its own of what it needs.

## Next

1. The library in the real gyt or lopan: it is what has found the most.
2. The checker on new code while it is written, where mistakes are still being made.
3. Signatures or wrappers for libc: safe code can't print yet.
4. Datatype views and typestate, if a mistake we have seen asks for them.

## What porting gyt_gc.c showed (2026-12-27, in `.cache/gyt`)

gyt 6aca700 with cbelt's base in place of its own, then `gyt_gc.c` ported. All
of gyt's tests pass, with the sanitizers and against git.

- Lint found 227 things in the untouched file: 150 missing signatures (76
  functions), 69 bare indexes, 8 others. Signatures and `COUNTED` on seven
  structs left 111. Ported: 0, with 21 unsafe lines of 533 in 6 places:
  `void *` of thread functions (2), `qsort` (2), `argv` (2).
- `COUNTED` works for all of gyt, not only the ported file. Four places wrote
  an element before counting it, and now count first. `v[count++] = x` is fine.
- Bugs in gyt it brought up: `Str8Lit(c ? "a" : "b")` in `gyt_merge.c` takes
  the size of a pointer, so the message is cut to 7 bytes; `Min(n, Rng())` in
  `tests/prop_test.c` calls the function twice and writes past its buffer.
- An off-by-one planted in a loop of `gyt_gc.c`: the original runs on and exits
  0, the port traps.
- Speed: `add`, `gc`, `status` the same. LZ on 16 MB at once compresses about
  18% slower, bounds checks or not: most of it is the arena giving memory back
  after a release of over 4 MB, the rest is not explained.

Since then thread functions and sorting are typed, `Min` evaluates once, and 9
unsafe lines are left.

## Brands (2026-12-27)

Complete signatures mean that little is inferred, so the checker needn't keep to
what ML can infer. What it keeps to instead is that a signature stays readable.

- Brands have subtyping, upwards in groups. That is no ML: there it would be a
  function in the source, and we don't want one in the C.
- The `'k` of a call is never widened to make two arguments fit. With plain
  subtyping `same(commit, tree)` is well typed, both being objects.
- A variable's type never changes; what is known of it may. A local's brand is
  solved from all that goes in, so the order of the lines is no matter. What
  changes from line to line (released, not null) is for the next step.
- The error for a local that is too wide stands where it is used, and not at the
  line that widened it. Naming that line, too, would be better.

In gyt: the kinds of object with `file` (a manifest or a whole chunk) are
`object`, and `content`, which names none, is only a `hash`. `gyt_gc.c` needs no
word on any local. Six mistakes were planted, each a hash of the wrong kind; all
six were found. `newtype` was tried on made-up code only so far.

## What is own (2026-12-27)

`own` in a signature, and a walk along each way of a function (`tool/own.c`).
What may be true of a variable is a set (held, gone, never had), so loops come to
an end by themselves. In gyt, all 34 files as they are: nothing found, and
nothing wrongly. Each of the 172 releases taken out, then written twice, one at
a time: all noticed (`just cbelt-release` in `.cache/gyt`).

In gyt only scratch is `own`. A file is only owned if it isn't -1, and arenas are
kept in structs: each needs something more. A lock is no value that can be held,
and has words of its own (below). `never` is taken at its word, C's `_Noreturn` is not looked at.

## Regions (2026-12-27)

A region is a set of origins (`tool/region.c`): static, a parameter's, a scope,
the stack. The solver works out the set of each local; `tool/own.c` knows where
a scope ends, and what is dead from there on. This is nearer to how Rust's newer
borrow checker thinks than to ML's regions, which are inferred and nested.

gyt 6aca700 in `.cache/gyt`: 80 fields of its headers had to say where they
point. Two things had to be said that no comment did: `Config_GetOr` may return
its `def`, and `Repo_FullRefName` its `name`, neither made in the arena given.

A script wrote the obvious signatures for the other 33 files (1651) in a copy.
90 findings about regions, most of them the script's guesses. One is gyt's:
`Repo_PutManifest` leaves `m->top` pointing into scratch it has released. Both
callers drop `m`, so nothing goes wrong today.

Known to be too strict: a list on scratch of strings that aren't (`OS_DirList`)
has one 'r for both. A second parameter for `String8List` would tell them apart,
and make every signature with one longer.

## Callbacks (2026-12-27)

gyt's 360bff7 is found: `OS_ParallelRun` as it was then, taken from git, at its
`fn(ctx)` (`just cbelt-parallel` in `.cache/gyt`).

There is no word for effects. In C a function has no hidden variables, so what it
can make things in is in its arguments, or global. The type of `ctx` says it all,
and the arena is the leave to make things. (Koka and the like need effects in
types because a closure hides what it holds.)

It asks more than it must: a function that is given an arena and makes nothing
there counts as one that does.

In gyt: 12 calls hand a function on. 10 are right as they are; the 2 in
`gyt_proto.c` want the comment "never a scratch arena" as `where 'r != scratch`.
Not looked at: a function kept in a struct with its context, `{ fn, ctx }`. The
two agree there on an 'a that only the struct knows. Nor data races.

## Locks (2026-12-27)

`locks`, `unlocks`, `locked` and `under` in signatures and fields. The walk of
`tool/own.c` carries the set of locks held, as it does what is `own`.

A lock is known by how it is written (`r->packs.lock`), not by where it points.
That needs no analysis of aliases, and the reader sees what the checker sees. The
price: by another name it is another lock, and correct code may have to be
written with one name.

In gyt each lock and unlock was taken out or doubled, one at a time: 98 of 98
noticed (`just cbelt-locks`). Not seen: two locks taken in two orders, and data
that is shared but has no `under`.

## Tags (2026-12-27)

A tree's entry holds a tree, a file or something else, and only its `kind` knows.
`type TreeEntry (?'k : object)` says there is some brand, and `e->kind ==
Entry_Dir` tells which. In ML this is a datatype or a GADT with a match; here the
`if` that C has anyway does it.

C can write to `e` after the test, and ML can't, so what was learnt is forgotten
at a write to it, or a call that could write. That is why it is kept in the walk
and not in the variable's type.

A brand that only a result has (`eat_hash : ... -> Hash 'k`) is a claim nobody
checks. It is for where bytes become values. They are easy to find, by reading
the signatures, and there should be few.

## Eight files of gyt (2026-12-27)

`gyt_gc.c`, `gyt_store.c`, `gyt_pack.c`, `base_lz.c`, `gyt_proto.c`, `gyt_index.c`,
`gyt_chunk.c` and `gyt_repo.c` are ported in `.cache/gyt`. All of gyt's tests pass; add, gc, status, log and a
clone take as long as before, within the noise. A status of 20,000 files is some 2 to 5%
slower. LZ alone, on 16 MB, is some 7% slower for the checks.

What each asked of cbelt that wasn't there:

| File | |
|---|---|
| gc | growing arrays; `void *` that is known |
| store | a buffer, bytes read and written, arrays as bytes, counted pairs, a typed sort; constants with types; locks; slices of two regions |
| pack | an array that grows in place |
| lz | arrays as slices, loads, runs; what isn't zeroed holds no pointers |
| proto | room that is used again; tags |
| index | elements moved in a slice; a counted pair cut; parameters of a struct that is only named |
| repo | a slice copied; lists of pointers; two pointers compared wherever they point |

Found in gyt on the way, and mended in the copy only:

- `Store_Durable` reads and empties the list of what to flush without its lock.
  An object noted while it flushes would be forgotten. All who call it do so
  between threads' work, as far as I can see, so it takes a new caller to matter.
- `Manifest_Decode` leaves a count of chunks beside a null list of them.
- A test (`exact insert offset`) fails by itself once in 256 runs: it puts "hello"
  into random bytes, and a byte after it may be an h.

Found in cbelt by the last of them: a pointer to anywhere could be pushed on a list of
pointers; a function that says `locks` was not held to it; a lock taken on one branch
counted as held after it.

`WorkStack` keeps items of any size as bytes, so its push and pop stay unsafe. Its type
doesn't say of what it is a stack, so a worker that pops something else is not seen.

Found in the port, by gyt's tests and not by cbelt: `Min(n, body_avail(c))` called
it twice. cbelt's `Min` now evaluates once.

## lopan (2026-12-27)

0.9.0 (40d2fe7) in `.cache/lopan`, on Linux: cbelt's arenas and strings in place of
its own, its index's tables counted, and one file ported, `lopan_group.c`. Its whole
suite passes, the output is the same to the byte, and a scan takes as long.

What cbelt's base found, by the gaps it leaves between things under AddressSanitizer:

- `watch_dirs` has room for a directory per file and 34 more, and writes each on the
  way down to a file. Twelve files, each twelve deep: room for 46, 145 written, and
  13 of them then overwritten. lopan's own sanitizer build says nothing.
- The view keeps a file's text and colours where the project keeps them. When a
  source sends its whole index again, that arena is cleared and used again before the
  view copies them. In lopan's tests the old bytes were still there each time.

Neither is mended in lopan. What growing in place costs: some ten places push one
thing after another and take them for an array; each had to say so (`ArenaPushPackedNoZero`).

The checker, on all 47 files as they are: nothing wrong with its scratch arenas, and
that is so. Each of the 110 releases taken out, then written twice: all noticed.

**Numbers.** lopan's numbers are all `u32`: nodes, the strings of ids, members of a
group. `newtype` told them apart, but not where they are used most, as an index. So
a table now says what it is indexed by: `Index.nodes : Node 'r ptr 'r by Ix node`.
Seven mix-ups were planted in `lopan_group.c`: clang saw none, cbelt six. The seventh
swaps two counters. Both begin at a constant, and so mean nothing yet.

**Arenas that end.** gyt's live as long as the program; lopan gives back some forty,
most of them in structs. That asked for the most:

- `ArenaAlloc` gives something `own`; what is to last is `ArenaForever`'s.
- A field may be `own`. A struct is then owned field by field, by path
  (`ix->node_arena`), as a lock is known. By another name it is another thing, but for
  a local that was just read from a field, or put in one: that is followed, because
  `old = v->ix; v->ix = 0; Idx_Release(old);` is how C moves something out.
- What is put in a struct lives as long as the struct from then on, whatever scope
  it was made in.
- `clears`: a function that empties what it is given says so, and what its caller has
  from there is dead after the call. Without that word the second mistake above
  could not be seen from outside.

With these, and the types written down, the second mistake is an error at its line
(`tests/own/kept.c`). Of the 164 places in lopan that release an arena, or something
that owns one, 162 were noticed when written twice, and 144 when taken out. The rest
are where it isn't declared who owns it (a global, an array of arenas, what comes from
`calloc`), where there was a finding already, or in a file that my setup couldn't read.
That was with only what owns declared, and few functions' signatures.

Where it is coarse: a struct has one `'r` for all its arenas. When one of them is
released, all that is only known to be in `'r` is dead. What was made here, in an
arena of its own, is not. Two regions in the struct's type tell them apart.

## What it found first (2026-12-28)

The question is what the tools report before anybody has read the code for mistakes.
Of six problems so far, four came from the library: `Str8Lit`'s macro, arenas under
AddressSanitizer (twice) and a bounds check. Two came from the checker, both without
harm today. The overflow in lopan's `watch_dirs` was seen by reading.

Since then, asked of all of lopan and gyt:

- **Numbers.** `lopan_index.c` ported and `lopan.h` typed, then the functions of the
  view: no node's number is used for another. `src` and `dst` were swapped for
  `src_id` and `dst_id` at 128 places, one at a time: 89 noticed. Of the other 39, 22
  only compare with NODE_NONE, which has no meaning of its own. With `lopan.h` alone
  it was 42.
- **`option`.** Each function that returns a pointer and has a `return 0` was marked,
  by a script: 22 in lopan, 13 in gyt. No use without a test is wrong. Some 25 places
  are right because of another variable (`c <= 0 ? a : b`, a count that is 0), which
  cbelt can't see, and complains.
- **`clears`.** `OutStr` may write out what the buffer holds and start again, and a
  string from `OutString` is gone then. Nothing in lopan's header said so. The one
  place that writes out so doesn't keep such a string.

So the checker has yet to find something that hurts, in two finished and well tested
projects. That is where it has the least to find.

## The heap (2026-12-28)

To the checker a thing on the heap is an arena with one thing in it: `own`, by path, was
there already. New is that a struct may be such a thing itself (`heap type`), and that
owning tells things apart. A list has one `'r`, so freeing a node would end all of it;
but if `next` owns its node, that isn't the one `n` has. No region for each object, as
Rust has it, and no rule of one writer: who moves or frees what others look at says
`clears`. Shared things stay out.

Left out, though asked about: `result`. A dropped answer is for `warn_unused_result`,
and no mistake with an output that wasn't set has been seen.

On real code only in a port of a small hash table: gyt and lopan hardly use the heap.

## What allocation costs

Arenas should be cheap enough that nobody avoids them, so `just bench` measures them next
to `malloc`. What makes them fast:

- Up to 64 KB of room, an arena is one block from `malloc`.
- A bigger one that is released is kept, up to 8 of them for all threads, with at most
  256 KB or so of real memory each. Asking the system again took 4 to 7 microseconds.
- The usual push is inline.
- Memory that comes from the system is zero already. `peak` says how far it was written
  to, and only that is zeroed.

The price: in a normal build, using an arena after its release may read something else
instead of crashing. `cbelt lint` finds that, and with AddressSanitizer bigger arenas are
not used again, so it is seen there.

`HeapNew` is `calloc`. A pool of our own was not built: it would gain a few nanoseconds,
and break when something from `malloc` is given to `HeapFree`.
