# cbelt: design

What was decided, and why. The rules themselves are in [rules.md](rules.md).

cbelt is a type checker and a minimal base library for C. A project that uses it is still
an ordinary C project. Types live beside the code in `.cbelt` files, and without the
checker `cbelt.h` is just a library.

## Principles

- **A feature has to catch a mistake seen in real code,** and the signature has to stay
  readable at a glance.
- **Signatures are complete.** Every function has one, also `static` and unsafe ones. It
  is more to write, and everything else relies on it.
- **The C stays clean.** Annotations go in `X.cbelt` beside `X.h` or `X.c`. Only `COUNTED`
  and `CBELT_UNSAFE` are in the code. `//@` comments work too.
- **Indexing stays C.** `s.v[i]`, not an accessor function.
- **One file at a time.** A file is checked if it includes `cbelt.h` itself. Getting it
  through another header doesn't count.
- **Unsafe code says why.** `#define CBELT_UNSAFE "reason"` skips the bodies up to the
  `#undef`, never the signatures. `-DCBELT_UNSAFE` is rejected.
- **The library is minimal.** It has what nearly every program needs. Names that may
  clash, such as `Min`, are in `cbelt_lib.h`.

## How it is checked

| | |
|---|---|
| `tool/sig.c` | reads signatures |
| `tool/source.c` | finds them, and matches them with the C |
| `tool/lint.c` | banned operations, unsafe ranges, signatures against C types |
| `tool/kind.c` | kinds, types, fields, constants |
| `tool/brand.c`, `solve.c` | brands: everything that flows into a local, solved at the end |
| `tool/region.c` | where a pointer may point |
| `tool/own.c` | follows each path of a function: what is held, dead, locked or 0 |

Each function is checked alone, against the signatures of what it calls. A wrong signature
on an unsafe function is believed, and so is what follows from it.

The checker is C with libclang. `tool/sig.c` needs no libclang and is safe cbelt C. Most of
the rest is unsafe.

## Bounds

A slice names the field that holds its length:

    typedef struct { usize count; u32 *v COUNTED(count); } U32Slice;

`COUNTED` is the `counted_by` attribute, or nothing if the compiler doesn't have it. With
`-fsanitize=bounds -fsanitize-trap=bounds`, `s.v[i]` past the end stops the program.

- Bounds are checked at run time. Refinement types such as `n < s.count` would need loop
  invariants, and C lets facts change behind the checker's back.
- `u32 *p = s.v; p[i]` isn't caught at run time, so indexing a bare pointer is banned.
- Clang needs the count declared before the pointer. That is why `String8` is `{size, str}`.
- Clang checks the count of a pointer from version 21 on. 19 and 20 take the attribute and
  check nothing, so there it is left out.
- With GCC the counts are left out. GCC 16.2 calls `f` twice in `f().str`, at any level of
  optimization, if `str` has a count. `-DCBELT_GCC_COUNTED` turns them on for code that
  never writes that.
- The count is raised before the element is written: `v[count++] = x` works, and
  `v[count] = x; count++` traps.

- `counted_by` belongs to one pointer, and C knows nothing of others with the same count. If
  one is made anew with more, the check lets the others be read past their end. So lint refuses
  to make one by itself, and `MakeTables` keeps the count at 0 until all are made.

AddressSanitizer doesn't see an overrun from one object in an arena into the next. Under it,
cbelt's arenas poison what isn't pushed and leave gaps of 16 bytes.
`ArenaPushPackedNoZero` leaves none, for arrays that grow in place.

## Brands

- Brands have subtyping, upwards in groups. In ML that would be a function call in the
  source, and the C should have none.
- The `'k` of a call is never widened to make two arguments fit. Otherwise
  `same(commit, tree)` would pass, both being objects.
- The type of a variable never changes. A local's brand is solved from everything that goes
  in, so the order of the lines doesn't matter.
- For a local that is too wide, the error stands where it is used, not at the line that
  widened it.
- A brand that only a result has (`eat_hash : ... -> Hash 'k`) is a claim nobody checks. It
  is for the place where bytes become values.

## Hash maps

Three programs had 22 hash tables, nearly all the same loop. The library has two maps, from a
number or a text to a number, and no macro for keys of any type.

- `HashMap` has keys and values in two arrays, at most half full. A list of items with a table
  of places beside it would keep the order they were added in, but was up to 3.5 times slower
  to look something up in.
- The slot is the highest bits of a product. Addresses at even distances, as objects of one
  size have, then spread well: at most 4 steps on average, where the bits in the middle took
  up to 50. Neighbours stay near each other, which is faster than a full mix.
- `Str8HashMap` has that list, as the text must be read in any case. Half of the hash is in
  the table, so most texts that differ are never read.
- `Find` and `Add` give a pointer, not an index: a test that is forgotten is found by the rule
  there is for what may be 0.
- A pointer to a value that is kept over an `Add` isn't found, nor is one into a `GrowingArray`
  over a `Push`. The old copy is still there on the arena, so nothing else is overwritten, but
  what is written to it is lost.

## Ownership

What may be true of a variable is a set: held, gone, never had. Sets are joined where paths
meet, and loops end by themselves because the sets are small.

- A field may be `own`. A struct is then owned field by field, by path (`ix->node_arena`).
- What is moved through a local is followed, because `old = v->ix; v->ix = 0; free(old);` is
  how C moves something out of a struct.
- When a thing ends, only what it owns ends with it, not everything it points to.
- A thing on the heap is treated as an arena with one thing in it. Owning tells the nodes of
  a list apart, so they don't need a region each.
- There is no rule of one writer, as Rust has it. A function that frees or moves what others
  may look at says `clears`.

Shared ownership and owners in arrays aren't followed. An arena is usually the better place
for such things. web/questions.html says what to do in each case, and why.

## What may be 0

Of each pointer the set of what it may be is followed: there, or 0. A test narrows it.

Programs that read data that may be missing say so once and rely on it later:
`n = p ? p->count : 0`, then a loop up to `n`. So a second fact is followed, "if this isn't 0,
that isn't". It is only kept between local variables whose address nobody has, it ends when
either is written to, and it is found by asking what a test of the value would show. In a
program of 52 files a third of the complaints about `option` were of this kind, and all of
those were false.

## Regions

A region is a set of origins: static, a parameter's, a scope, the stack. The solver works out
the set of each local, and the flow analysis knows where a scope ends. This is closer to
Rust's borrow checker than to ML's regions, which are inferred and nested.

It is coarse in one place: a struct with one `'r` keeps everything in it. A type can take
several regions to tell its parts apart, and its signatures get longer.

## Callbacks

There is no word for effects. A C function hides nothing: what it can allocate in is in its
arguments, or global. So the type of `ctx` says enough. A function that is given an arena
counts as one that allocates in it, even if it doesn't.

A function kept in a struct with its context, `{ fn, ctx }`, isn't checked.

## Locks

A lock is known by how it is written (`r->packs.lock`), not by where it points. That needs no
alias analysis, and the reader sees what the checker sees. By another name it is another
lock, so correct code may have to use one name.

Two locks taken in opposite orders aren't seen, nor is shared data without `under`.

## Tags

`type Entry (?'k : object)` says that there is some brand, and `e->kind == Entry_Dir` tells
which. In ML this is a datatype with a match. C can write to `e` after the test, so what was
learnt is forgotten at a write, or at a call that could write.

## What allocation costs

Arenas should be cheap enough for one small tree. `just bench` measures them next to `malloc`.

- `ready` says how much of an arena can be used at once. On Windows memory is committed step
  by step, and `ready` grows with it. Elsewhere it is all of it.
- Reserved memory can't be written to until an arena needs it. A system that doesn't
  overcommit (`vm.overcommit_memory` = 2) counts all that can be, touched or not, and would
  refuse an arena of some GB.
- In WebAssembly nothing can be reserved, so every arena is from `malloc`, and a big one is
  cut: above 64 MB to a 128th, between 32 and 384 MB. `ARENA_CUT` and `SCRATCH_RESERVE` can
  be set when `cbelt.c` is compiled.
- Up to 64 KB, an arena is one block from `malloc`.
- Bigger ones are kept after their release and used again, up to 8 for all threads, each with
  about 256 KB of real memory. Asking the system again took 4 to 7 microseconds.
- The usual push is inline.
- New memory from the system is zero already. `peak` says how far it was written to, and only
  that is zeroed.

**Huge pages on Linux.** If `/sys/kernel/mm/transparent_hugepage/enabled` says `always`, the
system may back an arena with 2 MB at its first touch in place of 4 KB, because all of its room
is mapped and usable. A program with many big arenas that hold little can so take a few MB
more. One was measured with arenas of its own, which open their room 1 MB at a time, and with
cbelt's: up to 2.8 MB more of 230, and no difference with huge pages off. It is left as it is,
as huge pages also save time. To see what they cost a program, turn them off for it with
`prctl(PR_SET_THP_DISABLE, 1, 0, 0, 0)` and compare.

The price: in a normal build, using an arena after its release may read other data instead of
crashing. `cbelt lint` reports it, and with AddressSanitizer bigger arenas aren't used again.

`HeapNew` is `calloc`. A pool would gain a few nanoseconds, and break when something from
`malloc` is given to `HeapRelease`.

## Left out

- **Refinement types.** See Bounds.
- **A `Result` type.** For an answer that must not be ignored, compilers have
  `warn_unused_result`.
- **Option for numbers,** such as a file descriptor that is -1. No mistake seen that it would
  catch.
- **Purity.** It could be checked. No mistake seen that it would catch.
- **Counting owners.** How many there are is mostly known only at run time.
