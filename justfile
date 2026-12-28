cc      := env_var_or_default("CC", "clang")
warn    := "-std=c11 -Wall -Wextra -Wshadow -Iinclude"
# s.v[i] past s.count traps
bounds  := "-fsanitize=bounds -fsanitize-trap=bounds"
checked := "-g -O1 -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer"

tool    := "tool/sig.c tool/source.c tool/lint.c tool/kind.c tool/region.c tool/solve.c tool/brand.c tool/own.c tool/tell.c tool/main.c"
tool_bin := "dist/cbelt"
sources := "include/*.h src/*.c tool/*.c tool/*.h tests/*.c bench/*.c"

# list recipes
default:
    @just --list

# the library and the tool: dist/libcbelt.a, dist/cbelt
build:
    mkdir -p dist
    {{cc}} {{warn}} {{bounds}} -O2 -g -c src/cbelt.c -o dist/cbelt.o
    ar rcs dist/libcbelt.a dist/cbelt.o
    {{cc}} {{warn}} {{bounds}} -O2 -g {{tool}} dist/libcbelt.a -lclang -o dist/cbelt

# every test, optimized with bounds checks, then with the sanitizers
test:
    mkdir -p dist
    {{cc}} {{warn}} {{bounds}} -O2 -g src/cbelt.c tests/unit.c -o dist/unit
    dist/unit
    {{cc}} {{warn}} {{bounds}} -DCBELT_FILL=0xa5 -O2 -g src/cbelt.c tests/unit.c -o dist/unit-filled
    dist/unit-filled
    {{cc}} {{warn}} {{checked}} src/cbelt.c tests/unit.c -o dist/unit-checked
    dist/unit-checked
    {{cc}} {{warn}} {{checked}} src/cbelt.c {{tool}} -lclang -o dist/cbelt-checked
    ASAN_OPTIONS=detect_leaks=0 bash tests/lint.sh "$PWD/dist/cbelt-checked"
    ASAN_OPTIONS=detect_leaks=0 just tool_bin=dist/cbelt-checked lint

# the library's tests on this machine only, without libclang: with another compiler, or on macOS
test-library:
    mkdir -p dist
    {{cc}} {{warn}} {{bounds}} -O2 -g src/cbelt.c tests/unit.c -o dist/unit
    dist/unit

# for Windows, by a cross compiler (nix develop .#windows), under Wine in a folder of its own
test-windows:
    mkdir -p dist/windows
    if [ -n "${MCF_DLLS:-}" ]; then cp -f $MCF_DLLS dist/windows/; fi
    $CC {{warn}} -O2 -g src/cbelt.c tests/unit.c -lpthread -o dist/windows/unit.exe
    WINEPREFIX="$PWD/dist/windows/wine" WINEDEBUG=-all WINEDLLOVERRIDES="mscoree,mshtml=" bash tests/unit_each.sh wine dist/windows/unit.exe

# for the web, in Node (nix develop .#web)
test-web:
    mkdir -p dist/web
    emcc -std=c11 -Wall -Wextra -Iinclude -DNO_THREADS {{bounds}} -O2 -sALLOW_MEMORY_GROWTH -sMAXIMUM_MEMORY=4GB -sEXIT_RUNTIME src/cbelt.c tests/unit.c -o dist/web/unit.js
    bash tests/unit_each.sh node dist/web/unit.js

# how long memory takes, next to malloc
bench:
    mkdir -p dist
    {{cc}} {{warn}} {{bounds}} -O2 -g src/cbelt.c bench/memory.c -o dist/bench-memory
    dist/bench-memory

# the web site (web/): are its examples as cbelt says, and do its links lead somewhere?
site: build
    python3 web/check.py {{tool_bin}} include {{cc}}

# cbelt's own code, by its own rules
lint:
    {{tool_bin}} lint src/cbelt.c {{tool}} tests/unit.c -- -std=c11 -Iinclude -Itool

fmt:
    clang-format -i {{sources}}

fmt-check:
    clang-format --dry-run -Werror {{sources}}

# the editor support's grammar
editor:
    make -C editor test

# compile_commands.json for clangd
compdb:
    #!/bin/sh
    printf '[\n' > compile_commands.json
    first=1
    for f in src/cbelt.c {{tool}} tests/unit.c; do
        [ $first = 1 ] || printf ',\n' >> compile_commands.json
        first=0
        printf '  {"directory": "%s", "file": "%s", "command": "%s %s -Itool -c %s"}' \
            "$PWD" "$f" "{{cc}}" "{{warn}}" "$f" >> compile_commands.json
    done
    printf '\n]\n' >> compile_commands.json
