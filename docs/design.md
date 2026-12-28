# cbelt: design so far

Status: design agreed in conversation on 2026-12-27; the library, the linter, the checker's brands and what is `own`, regions and callbacks are built.

cbelt is a base library, a linter and (later) a type checker for a disciplined
dialect of C. A project that uses it is still an ordinary C project: any
compiler builds it, types live in `//@` comments, and without the tools
`cbelt.h` is just a standard library.

## Decided

- A file opts in with `#include <cbelt.h>`.
- `#define CBELT_UNSAFE` ... `#undef CBELT_UNSAFE` marks code the tools let pass.
- Normal indexing syntax stays: `s.v[i]`, no accessor function.
- No refinement types for now.
- Annotations may stand in `X.cbelt` beside `X.h` or `X.c` in place of comments in
  the code. `COUNTED` and `CBELT_UNSAFE` stay in the code.
- `CBELT_UNSAFE` skips bodies, never signatures.
- Signatures are complete: every function has one, `static` and unsafe ones, too.
  It is more to write, and it is what makes the rest worth something.
- gyt's port in `.cache/` is an experiment: nothing goes from it into gyt.
- The linter and the checker are in C, with libclang (`tool/`). What needs no
  libclang is itself safe cbelt C (`tool/sig.c`).
- A nix flake, like the other projects.

## Proposed, not yet confirmed by Ailrk

- The macro holds a reason: `#define CBELT_UNSAFE "hot loop"` (lint wants one).
- Only a file that includes `cbelt.h` itself is opted in, not one that gets it
  through another header. Unsafe ends with the file it is written in.
  `-DCBELT_UNSAFE` is rejected.
- Macros that may clash (`internal`, `global`, `Min`, `Assert`) go in an
  optional header.
- CI counts unsafe lines and fails if they rise without approval.

## Bounds

Slices name the field that holds their length:

    typedef struct { u64 count; u32 *v COUNTED(count); } U32Slice;

`COUNTED` wraps the `counted_by` attribute (nothing where it is missing). Build
with `-fsanitize=bounds -fsanitize-trap=bounds`. Tried with a 4-element slice
on clang 23.1.4 and gcc 16.2.0 at -O2:

- `s.v[i]` and `s->v[i]` out of range trap.
- `u32 *p = s.v; p[i]` is NOT caught: the linter should warn when a bare
  pointer is indexed.
- clang needs `count` declared before `v`; gcc takes either order. `String8`
  is `{str, size}`, so it would have to swap. In gyt and the lopan projects
  the only positional `(String8){...}` literals found are the `Str8` and
  `Str8Lit` macros; other forms of initialiser were not searched for.
- In gyt no cost was measurable (see below).

ASan by itself does not see an overrun from one arena object into the next, so
under ASan cbelt's arenas poison what is not pushed and leave gaps of 16 bytes.
`ArenaPushPacked` leaves none, for arrays that grow in place (lopan's `Out`).

## Memory

Arenas, scoped scratch, growable arrays, pools with generational handles.
`malloc`/`free` only in unsafe code.

## Types, later

ML-style: signatures written, locals inferred. In order: brands
(`Hash commit`), abstract types (`NodeIx`, `StrIx`) and options; linear scopes
and locks; regions and callback effects; datatype views and typestate.

## Base layers to merge

- `~/repo/gyt/src/base` and `~/repo/lopan/src/base_*`. The lopan projects
  share lopan's copy.
- lopan's arena has more: it commits memory in steps and gives it back
  (`peak`, `committed`). Its string layer has more functions, too.
- Both compute `sizeof(T) * (n)` unchecked in `PushArray` and test
  `start + size > cap`, which can wrap. cbelt checks both; gyt and lopan still
  have them.
- Left out so far: hashing, sorting, interning, the OS layer, Windows and wasm,
  the raw writers (`PutU64`, `PutLE`), growable arrays and pools.

## Next

1. (done) flake, justfile, `cbelt.h`, the page of rules
2. (done) The linter: banned operations, unsafe ranges, signatures against C types
3. Port `gyt_gc.c` (done, below), `base_lz.c` and a part of a long-running program
4. The checker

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

To do because of it: typed thread functions and a typed sort in the library
would take away four of the six unsafe places. `Min` that evaluates once.

## Brands (2026-12-27)

Complete signatures mean that little is inferred, so the checker needn't keep to
what ML can infer. What it keeps to instead: **a feature is added if it catches a
mistake we have seen, and the signature can still be read at a glance.**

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

Only scratch so far. A lock (`gc_lock`) is no value that can be held, a file is
only owned if it isn't -1, and arenas are kept in structs: each needs something
more. `never` is taken at its word, C's `_Noreturn` is not looked at.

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
`gyt_gc.c` has 9 unsafe lines left of 21: `qsort`, and `argv` twice.

Not looked at: a function kept in a struct with its context, `{ fn, ctx }`. The
two agree there on an 'a that only the struct knows. Nor data races.

## Six files of gyt (2026-12-27)

`gyt_gc.c`, `gyt_store.c`, `gyt_pack.c`, `base_lz.c`, `gyt_proto.c` and `gyt_index.c`
are ported in `.cache/gyt`. All of gyt's tests pass; add, gc, status, log and a
clone take as long as before, within the noise. A status of 20,000 files is some 5%
slower (24 ms, now 25). LZ alone, on 16 MB, is some 7% slower for the checks.

What each asked of cbelt that wasn't there:

| File | |
|---|---|
| gc | growing arrays; `void *` that is known |
| store | a buffer, bytes read and written, arrays as bytes, counted pairs, a typed sort; constants with types; locks; slices of two regions |
| pack | an array that grows in place |
| lz | arrays as slices, loads, runs; what isn't zeroed holds no pointers |
| proto | room that is used again; tags |
| index | elements moved in a slice; a counted pair cut; parameters of a struct that is only named |

Found in gyt on the way, and mended in the copy only:

- `Store_Durable` reads and empties the list of what to flush without its lock.
  An object noted while it flushes would be forgotten. All who call it do so
  between threads' work, as far as I can see, so it takes a new caller to matter.
- `Manifest_Decode` leaves a count of chunks beside a null list of them.
- A test (`exact insert offset`) fails by itself once in 256 runs: it puts "hello"
  into random bytes, and a byte after it may be an h.

Found in the port, by gyt's tests and not by cbelt: `Min(n, body_avail(c))` called
it twice. cbelt's `Min` now evaluates once.

