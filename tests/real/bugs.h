#ifndef BUGS_H
#define BUGS_H
#include <cbelt.h>
#include <stdio.h>

typedef struct { u8 b[32]; } Hash;
typedef struct { Hash id, tree; } Commit;
CBELT_SLICE(Names, String8);
typedef struct { Names names; } FileList;
typedef struct { u32 lock, waiting; } Store;
typedef struct { u32 count; u32 *v COUNTED(count); } Entries;
FileList parse(Arena *arena, String8 text);
u32 count_files(Hash tree);
void SpinLock(u32 *lock);
void SpinUnlock(u32 *lock);

typedef struct { Arena *arena; } Out;
String8 out_number(Out *o, u32 n);
void out_write(Out *o, String8 s);

typedef struct { u32 pos, next; i32 super; } Parser;
typedef struct { i32 start; } Token;
CBELT_SLICE(Tokens, Token);
usize token_at(i32 token);
Token *token_new(Tokens all, Parser *p);

typedef struct { u32 count; } Pattern;
b32 match_here(Pattern const *re, i32 at, i32 from);

i32 read_all(FILE *f);

typedef struct { Arena *arena; f64 const *x; } Expr;
Expr *expr_make(String8 text, f64 const *x);
f64 expr_eval(Expr const *e);
void expr_free(Expr *e);

typedef struct { u32 used; } Slot;
CBELT_SLICE(SlotSlice, Slot);
CBELT_HEAP_ARRAY(Slots, SlotSlice, Slot);

u8 const *read_at(u32 at, u32 n);
u64 number_at(u8 const *p);
typedef struct { u32 *chunks; } Found;
u32 sum_of(u32 const *p);
#endif
