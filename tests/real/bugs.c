/* Mistakes that real programs had, or that their code invited, each cut down to a few
 * lines: once as it was, and once as it should be. Marked as in tests/lint/bad.c.
 * Those that only show when the program runs are in tests/unit.c */
#include "bugs.h"
#include <cbelt.h>

/* ---- an object store ---- */

/* the list it gives back was made in scratch, and is gone when the caller has it */
FileList read_files_bad(Arena *arena, String8 text) {
    ArenaTemp t = ScratchGet(&arena, 1);
    FileList files = parse(t.arena, text);
    ScratchRelease(t);
    return files;                                   // expect: region region
}
FileList read_files(Arena *arena, String8 text) {
    ArenaTemp t = ScratchGet(&arena, 1);
    FileList files = parse(t.arena, text);
    FileList mine = { .names = NamesMake(arena, files.names.count) };
    for (usize i = 0; i < files.names.count; i++)
        mine.names.v[i] = Str8Copy(arena, files.names.v[i]);
    ScratchRelease(t);
    return mine;
}

/* "is there anything to write?" was asked before the lock was taken */
u32 flush_bad(Store *s) {
    if (!s->waiting)                                // expect: lock
        return 0;
    SpinLock(&s->lock);
    u32 n = s->waiting;
    s->waiting = 0;
    SpinUnlock(&s->lock);
    return n;
}
u32 flush(Store *s) {
    SpinLock(&s->lock);
    u32 n = s->waiting;
    s->waiting = 0;
    SpinUnlock(&s->lock);
    return n;
}

/* a count read from a file, and no list for it yet */
void decode_bad(Entries *e, u32 count) {
    e->count = count;                               // expect: forged-slice
}
void decode(Arena *arena, Entries *e, u32 count) {
    MakeCounted(arena, e->v, e->count, count);
}

/* one tree walks the files, the other the directories: both are 32 bytes */
u32 changed_bad(Commit c) {
    return count_files(c.id);                       // expect: brand
}
u32 changed(Commit c) {
    return count_files(c.tree);
}

/* ---- a viewer ---- */

/* writing may empty the buffer, and the text was in it */
void two_lines_bad(Out *o, u32 n) {
    String8 name = out_number(o, n);
    out_write(o, Str8Lit("name: "));
    out_write(o, name);                             // expect: region
}
void two_lines(Out *o, u32 n) {
    out_write(o, Str8Lit("name: "));
    out_write(o, out_number(o, n));
}

/* ---- a tokenizer: some numbers count bytes, some count tokens ---- */

void open_bad(Parser *p) {
    p->super = p->pos;                              // expect: brand
}
void open_here(Parser *p) {
    p->super = p->next - 1;
}
i32 parent_bad(Tokens all, Parser const *p) {
    return all.v[token_at(p->pos)].start;           // expect: brand
}
i32 parent(Tokens all, Parser const *p) {
    return all.v[token_at(p->super)].start;
}
/* the token may not fit, and then there is none */
void string_bad(Tokens all, Parser *p) {
    Token *t = token_new(all, p);
    t->start = p->pos;                              // expect: option
}
b32 string(Tokens all, Parser *p) {
    Token *t = token_new(all, p);
    if (!t)
        return 0;
    t->start = p->pos;
    return 1;
}

/* ---- a matcher: both numbers are an int in C ---- */

b32 star_bad(Pattern const *re, i32 at, i32 from) {
    return match_here(re, from, at + 2);            // expect: brand brand
}
b32 star(Pattern const *re, i32 at, i32 from) {
    return match_here(re, at + 2, from);
}

/* ---- a parser of settings ---- */

i32 load_bad(char const *path) {
    FILE *f = fopen(path, "r");
    if (!f)
        return -1;
    i32 result = read_all(f);
    if (result < 0)
        return result;                              // expect: own
    fclose(f);
    return result;
}
i32 load_untested(char const *path) {
    FILE *f = fopen(path, "r");
    i32 result = read_all(f);                       // expect: option
    if (f)
        fclose(f);
    return result;
}
i32 load(char const *path) {
    FILE *f = fopen(path, "r");
    if (!f)
        return -1;
    i32 result = read_all(f);
    fclose(f);
    return result;
}

/* ---- an evaluator: a tree with an arena of its own, that points to the caller's
 * variables ---- */

f64 eval_bad(String8 text, f64 const *x) {
    Expr *e = expr_make(text, x);
    if (!e)
        return 0;
    expr_free(e);
    return expr_eval(e);                            // expect: own
}
f64 eval_leaks(String8 text, f64 const *x) {
    Expr *e = expr_make(text, x);
    return e ? expr_eval(e) : 0;                    // expect: own
}
f64 eval(String8 text, f64 const *x) {
    Expr *e = expr_make(text, x);
    f64 result = e ? expr_eval(e) : 0;
    expr_free(e);
    return result + *x; /* x is the caller's, and still there */
}
void expr_free(Expr *e) {
    if (e && e->arena)
        ArenaRelease(e->arena);
}

/* ---- a table that grows ---- */

void grow_bad(Slots *t, Slot x) {
    Slot *first = &t->v[0];
    SlotsPush(t, x);
    first->used = 1;                                // expect: region
}
void grow(Slots *t, Slot x) {
    SlotsPush(t, x);
    t->v[0].used = 1;
}

/* ---- a reader of another program's memory: any read may fail ---- */

u64 used_bad(u32 keys) {
#define CBELT_UNSAFE "an offset into bytes that were read"
    u8 const *at = read_at(keys, 32) + 24;
#undef CBELT_UNSAFE
    return number_at(at);                           // expect: option
}
u64 used(u32 keys) {
    u8 const *k = read_at(keys, 32);
    return k ? number_at(k) : 0;
}

/* set to the copy that lasts before the scratch is given up: that is right */
u32 lasting(Arena *arena, Found *f) {
    ArenaTemp t = ScratchGet(&arena, 1);
    u32 *chunks = PushArray(t.arena, u32, 4);
    f->chunks = PushArray(arena, u32, 4);
    chunks = f->chunks;
    ScratchRelease(t);
    return sum_of(chunks);
}
u32 lasting_bad(Arena *arena, Found *f, b32 copy) {
    ArenaTemp t = ScratchGet(&arena, 1);
    u32 *chunks = PushArray(t.arena, u32, 4);
    if (copy)
        chunks = f->chunks;
    ScratchRelease(t);
    return sum_of(chunks);                          // expect: region
}
u32 lasting_loop_bad(Arena *arena, Found *f, u32 n) {
    u32 *chunks = f->chunks;
    u32 sum = 0;
    while (n--) {
        ArenaTemp t = ScratchGet(&arena, 1);
        sum += sum_of(chunks);                      // expect: region
        chunks = PushArray(t.arena, u32, 4);
        ScratchRelease(t);
    }
    return sum;
}
