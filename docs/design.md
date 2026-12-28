# cbelt: design so far

Status: design agreed in conversation on 2026-12-27; the library, the rules page and the linter are built, the checker is not.

cbelt is a base library, a linter and (later) a type checker for a disciplined
dialect of C. A project that uses it is still an ordinary C project: any
compiler builds it, types live in `//@` comments, and without the tools
`cbelt.h` is just a standard library.

## Decided

- A file opts in with `#include <cbelt.h>`.
- `#define CBELT_UNSAFE` ... `#undef CBELT_UNSAFE` marks code the tools let pass.
- Normal indexing syntax stays: `s.v[i]`, no accessor function.
- No refinement types for now.
- `CBELT_UNSAFE` skips bodies, never signatures; safe code calls only
  functions that have a cbelt signature.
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
- The cost in speed has not been measured.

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
3. Port `gyt_gc.c`, `base_lz.c` and a part of a long-running program
4. The checker
