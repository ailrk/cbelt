# Changes

A struct whose layout changed is named: whatever passes one between files built with
different versions has to be built again.

## 0.2.1, not released yet

The library is that of 0.2.0.

**New** in `cbelt lint`

- `newtype Ix ('t : thing) = u32 none 0xffffffff` names the value that means none. An
  `Ix node option` is then tested before it is used, as a pointer that may be 0 is. A file
  descriptor can be `own Fd option`.
- `option` on something that has no none, such as a `u32` or a `String8`, is a mistake. It was
  taken and meant nothing.

**Mended** in `cbelt lint`

- After `Code_Close(st->p)`, another pointer to the same project could be used, and nothing was
  said. Code that was fine before may have a new mistake reported.
- 0 for a parameter that is `clears ... option` was refused.
- A struct from `HeapNew` whose own fields are all `option` counted as not filled if the function
  returns a `void *`.
- A reason that clang-format puts on the line after `#define CBELT_UNSAFE` counted as missing.

## 0.2.0

**Renamed**

| Before | Now |
|---|---|
| `CBELT_SLICE` | `Slice` |
| `CBELT_ARRAY` | `GrowingArray` |
| `CBELT_HEAP_ARRAY` | `HeapArray` |
| `HeapFree` | `HeapRelease` |

**New**

- `HashMap` and `Str8HashMap`, from a number or a text to a number.
- `MakeTables`: several arrays with one count, made together. `cbelt lint` refuses to make one
  of them alone.
- `ArenaFits(arena, T, n)`: is there room? For an `n` that comes from a file or another program.
- `CutCountedInPlace` and `NameCutInPlace` give the room back to the arena.
- The library works on Windows and on the web, and is tested on macOS, too.
- `type View ('r : region) where 'r != scratch` says it for every signature that takes a `View`.
- `cbelt lint`: a count, a flag or a second pointer may say that a pointer is there (option).

**Changed**

- `Arena` has another layout: `backed` and `ready` are new.
- Arenas take memory from the system bit by bit, so they work where it doesn't overcommit.
- Scratch has room for 1 GB in each arena, not 8. Another size: build `cbelt.c` with
  `-D'SCRATCH_RESERVE=GB(4)'`.
- `cbelt lint` lets the count of a pair in your own struct be set to 0.
- `COUNTED` is left out with GCC, and with Clang before 21.

**Mended**

- `NamePushInPlace` after `NameCut` ended the program.
- A comparison's `*(u32 const *)a` lost the number type its signature gives.

`Str8Hash` gives the same numbers as in 0.1.0.

## 0.1.0

The first one.
