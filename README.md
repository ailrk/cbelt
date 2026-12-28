# cbelt

A type checker and a minimal base library for C.

You write signatures for your functions in a separate file, and cbelt checks the C
against them. These two are from a shop:

    find_orders : Arena 'r ptr -> Id customer -> Ids order 'r
    order_price : Id order -> u32

In C, the ids of customers and orders have the same type. cbelt reports it when you pass a
customer's id to `order_price`. The `'r` says that the list of orders is stored in the arena
you pass in, so cbelt also reports it when the list is used after that memory is gone.

It checks that memory is given up exactly once and not used afterwards, that a pointer
that may be 0 is tested, that one kind of id isn't used as another, and that shared
fields are only touched with their lock held.

The base library is the bare minimum, about 1,500 lines: arenas, slices, strings, growing
arrays and hash maps. You can use it without the checker. `cbelt_lib.h` adds short names such as
`Min`, `ArrayCount` and `Assert`.

The guide is at <https://ailrk.github.io/cbelt/>.

## Try it

The library works on Linux, macOS, Windows and in WebAssembly. The checker runs on Linux.
With nix:

    nix shell github:ailrk/cbelt
    cbelt lint src/shop.c -- -std=c11 -Isrc

Or build it with just, Clang and libclang:

    just build       # makes dist/cbelt and dist/libcbelt.a
    just test

## Known limitations

Indexes are only checked at run time with Clang 21 or newer. GCC 16.2 has a bug that calls `f` twice in
`f().str` when the struct has a count, so cbelt leaves the counts out there.

The rules can still change, and cbelt isn't proven sound.
[What it doesn't catch](https://ailrk.github.io/cbelt/limits.html) has the list.

## For contributors

- `include/`, `src/`: the base library
- `tool/`: the checker
- `tests/`: `just test` runs them
- `web/`: the guide. `just site` checks its examples with cbelt
- `editor/`: syntax highlighting for Neovim
- [docs/rules.md](docs/rules.md): all rules
- [docs/design.md](docs/design.md): design decisions

## License

zlib, see [LICENSE](LICENSE). You can use the library in any program, open or closed.
