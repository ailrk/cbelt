# cbelt's parser for nvim: nvim/parser/cbelt.so, from the generated C
CC ?= cc
src := tree-sitter-cbelt/src

nvim/parser/cbelt.so: $(src)/parser.c $(src)/scanner.c
	mkdir -p nvim/parser
	$(CC) -shared -fPIC -O2 -I$(src) $^ -o $@

# after a change of grammar.js (needs tree-sitter and node)
generate:
	cd tree-sitter-cbelt && tree-sitter generate

test: nvim/parser/cbelt.so
	cd tree-sitter-cbelt && tree-sitter test

clean:
	rm -rf nvim/parser

.PHONY: generate test clean
