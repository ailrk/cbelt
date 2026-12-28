#ifndef RUN_H
#define RUN_H
#include <cbelt.h>
typedef void Fn(void *ctx);
typedef struct { Arena *arena; String8List *out; u32 n; } Job;
typedef struct { Job job; u32 depth; } Outer;
typedef struct { u32 n; } Plain;
typedef struct Chain Chain;
struct Chain { Chain *next; Arena *arena; };
void run(u32 count, Fn *fn, void *ctx);
void run_shared(u32 count, Fn *fn, void *ctx);
typedef struct hidden_tag Known;
struct hidden_tag { u32 n; };
void use_known(Known *k);
void use_tag(struct hidden_tag *k);
void run_later(Fn *fn, void *ctx);
void copy_in(void const *item);
void sort(void *items, u32 count, i32 (*order)(void const *a, void const *b));
void use_job(Job *job);
void work(void *ctx);
void work_plain(void *ctx);
i32 by_n(void const *a, void const *b);
i32 by_name(void const *a, void const *b);
String8 name_of(Arena *arena, u32 n);
#endif
