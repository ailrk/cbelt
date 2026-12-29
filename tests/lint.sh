#!/usr/bin/env bash
# the linter on files with known mistakes: every one found, and nothing else
# usage: tests/lint.sh PATH/TO/cbelt
set -u
red='' green='' off=''
if [ -t 1 ] && [ -z "${NO_COLOR:-}" ]; then red=$'\e[1;31m' green=$'\e[1;32m' off=$'\e[0m'; fi
cd "$(dirname "$0")/lint" || exit 2
cbelt=$1 fail=0
args="-std=c11 -I../../include"

# "expect: RULE..." is about its own line, "next line, expect:" about the one below
wanted() {
    awk 'NR > 1 && match($0, /expect: /) {
        at = NR + ($0 ~ /next line, expect:/)
        n = split(substr($0, RSTART + 8), r, " ")
        for (i = 1; i <= n; i++) print at, r[i]
    }' "$1"
}
want=$(wanted bad.c)
got=$("$cbelt" lint bad.c -- $args | grep -E '^bad\.c:' | sed -E 's/^bad\.c:([0-9]+):.*\[([a-z-]+)\]$/\1 \2/')
if ! diff <(sort -n <<<"$want") <(sort -n <<<"$got"); then echo "bad.c: < wanted, > got"; fail=1; fi
"$cbelt" lint bad.c -- $args >/dev/null; [ $? = 1 ] || { echo "bad.c: exit code"; fail=1; }

got=$("$cbelt" lint bad.c -- $args | sed -nE 's/^(other\.h:[0-9]+):.*\[([a-z-]+)\]$/\1 \2/p' | sort)
[ "$got" = "$(printf 'other.h:10 unsafe-open\nother.h:6 no-signature')" ] || { echo "other.h: got: $got"; fail=1; }
# signatures in apart.cbelt: the wrong one, the one of nothing, and the one that is missing
got=$("$cbelt" lint apart.c -- $args | sed -nE 's/^([a-z.]+:[0-9]+):.*\[([a-z-]+)\]$/\1 \2/p' | sort)
# the plain form is what programs read
want_apart=$(printf 'apart.c:11 no-signature\napart.cbelt:6 signature\napart.cbelt:8 signature\napart.cbelt:9 signature')
[ "$got" = "$want_apart" ] || { echo "apart.c: got: $got"; fail=1; }
# who only includes apart.h is not told of what only apart.c has
"$cbelt" lint apart_user.c -- $args | grep -qE '^apart.cbelt:[78]:' && { echo "apart_user.c: told of apart.c's"; fail=1; }
# what an #if leaves out is not missing, and what is nowhere is
config() { "$cbelt" lint config.c -- $args "$@" | sed -nE 's/^([a-z.]+:[0-9]+):.*\[([a-z-]+)\]$/\1 \2/p' | sort | tr '\n' ','; }
[ "$(config)" = "config.cbelt:10 signature,config.cbelt:3 kind,config.cbelt:7 kind," ] || { echo "config.c: got: $(config)"; fail=1; }
[ "$(config -DWITH_PARENT)" = "config.c:11 brand,config.cbelt:10 signature,config.cbelt:3 kind,config.cbelt:7 kind," ] || { echo "config.c, WITH_PARENT: got: $(config -DWITH_PARENT)"; fail=1; }
# a signature that is proposed is taken when it is written down
proposed='void f(int a[4], void (*fn)(int, char const *), unsigned char const *(*g)(void));'
sig=$(printf '#include <cbelt.h>\n%s\nint main(void) { f(0, 0, 0); return 0; }\n' "$proposed" >proposed_test.c; "$cbelt" lint proposed_test.c -- $args | sed -nE 's/.*from its C type: (.*) \[no-signature\]/\1/p')
printf '#include <cbelt.h>\n//@ %s\n%s\nint main(void) { return 0; }\n' "$sig" "$proposed" >proposed_test.c
[ -n "$sig" ] && "$cbelt" lint proposed_test.c -- $args >/dev/null || { echo "the proposed signature isn't taken: $sig"; fail=1; }
rm -f proposed_test.c
# in colour: the line it is about, and a mark under the word
pretty=$("$cbelt" lint --pretty bad.c -- $args | sed 's/\x1b\[[0-9;]*m//g' | grep -A3 "'malloc'" | tail -2)
[ "$pretty" = "$(printf '%s\n%s' "$(grep -n 'malloc(4)' bad.c | sed 's/: */ | /')" '   |           ^^^^^^')" ] || { echo "--pretty: got:"; echo "$pretty"; fail=1; }
"$cbelt" lint good.c -- $args || { echo "good.c: something found"; fail=1; }
"$cbelt" lint not_opted.c -- $args 2>&1 | grep -q 'not looked at' || { echo "not_opted.c: not said"; fail=1; }
"$cbelt" lint missing.c -- $args >/dev/null 2>&1; [ $? = 2 ] || { echo "missing.c: exit code"; fail=1; }
"$cbelt" lint missing.c -- $args 2>&1 | grep -qE '0 found|nothing found' && { echo "missing.c: said that nothing was found"; fail=1; }
"$cbelt" lint good.c -- $args -DCBELT_UNSAFE >/dev/null 2>&1; [ $? = 2 ] || { echo "-DCBELT_UNSAFE: let pass"; fail=1; }

# Str8Lit takes a literal and nothing else: of `c ? "a" : "b"` it once took the size of a
# pointer, and a message was cut off
lit() { printf '#include <cbelt.h>\nString8 f(int c) { (void)c; return Str8Lit(%s); }\n' "$1" | ${CC:-clang} $args -x c -fsyntax-only - 2>/dev/null; }
lit '"there is"' || { echo "Str8Lit: refuses a literal"; fail=1; }
lit 'c ? "there is" : "there are"' && { echo "Str8Lit: takes what is no literal"; fail=1; }

# brands: every one that goes where it shouldn't
cd ../brand || exit 2
for file in bad.c numbers.c tags.c ../lint/tables.c ../own/ways.c ../own/arenas.c ../own/kept.c ../own/option.c ../own/none.c ../own/heap.c ../own/places.c ../own/links.c ../region/bad.c ../callback/bad.c ../lock/bad.c ../real/bugs.c; do
    want_brand=$(wanted $file)
    got=$("$cbelt" lint $file -- $args | sed -nE 's/^([^:]+):([0-9]+):.*\[([a-z-]+)\]$/\2 \3/p')
    if ! diff <(sort -n <<<"$want_brand") <(sort -n <<<"$got"); then echo "$file: < wanted, > got"; fail=1; fi
    want=$want$'\n'$want_brand
done

if [ $fail = 0 ]; then echo "${green}✓${off} lint: $(wc -l <<<"$want") mistakes found, nothing else"; else echo "${red}✗ lint: failed${off}"; fi
exit $fail
