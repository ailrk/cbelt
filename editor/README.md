# cbelt in nvim

Colours for `.cbelt` files, and for `//@` lines in C.

    make -C editor        # nvim/parser/cbelt.so; needs a C compiler only

Then put `editor/nvim` on nvim's runtime path. With lazy.nvim:

    { dir = "~/repo/cbelt/editor/nvim", lazy = false }

or in `init.lua`, without a plugin manager:

    vim.opt.runtimepath:append("~/repo/cbelt/editor/nvim")

The `//@` lines need tree-sitter to be what colours C: nvim-treesitter does that,
or `vim.treesitter.start()` in a C buffer. `:InspectTree` shows what was read.

## What is here

- `tree-sitter-cbelt/`: the grammar (`grammar.js`), the parser made from it
  (`src/parser.c`), its scanner, written by hand (`src/scanner.c`), the colours
  (`queries/highlights.scm`) and tests
- `nvim/`: the file type, and the query that finds `//@` in C

After a change of the grammar: `make generate test`, with tree-sitter and node.

It only colours. What is right or wrong `cbelt lint` says: a line without its
`:` is read as one that goes on with the line before, and is not marked.
