/* functions handed on, and what they do to the arenas of who hands them:
 * marked as in tests/lint/bad.c */
#include "run.h"
#include <cbelt.h>
#include <cbelt_lib.h>

// next line, expect: signature
//@ no_such : Nobody ptr -> unit
void no_such(void *ctx);
// next line, expect: signature
//@ not_void : Job 'r 's ptr -> unit
void not_void(u32 *p);

void work(void *ctx) {
    Job *job = (Job *)ctx;
    Str8ListPush(job->arena, job->out, name_of(job->arena, job->n));
    Plain *plain = (Plain *)ctx;          // expect: pointer-cast
    Unused(plain);
}
void work_plain(void *ctx) {
    Plain *plain = ctx;
    plain->n++;
    use_job(ctx);                         // expect: type pointer-cast
}
i32 by_n(void const *a, void const *b) {
    Plain const *x = a;
    Plain const *y = b;
    return x->n < y->n ? -1 : x->n > y->n;
}

/* gyt's OS_ParallelRun, as it was before 360bff7: what fn makes on the scratch
 * of who calls is gone when `scratch` is given up */
void run(u32 count, Fn *fn, void *ctx) {
    if (count <= 1) {
        fn(ctx);
        return;
    }
    ArenaTemp scratch = ScratchGet(0, 0);
    u64 *threads = PushArray(scratch.arena, u64, count);
    threads = threads;
    fn(ctx);                              // expect: region
    copy_in(ctx);
    ScratchRelease(scratch);
}
/* and with its signature saying what it asks */
void run_shared(u32 count, Fn *fn, void *ctx) {
    ArenaTemp scratch = ScratchGet(0, 0);
    PushArray(scratch.arena, u64, count);
    fn(ctx);
    ScratchRelease(scratch);
}

//@ hands_on : Arena 'r ptr -> unit
void hands_on(Arena *arena) {
    Plain plain = { 1 };
    String8List list = { 0 };
    Job job = { .arena = arena, .out = &list };
    run(4, work, &job);
    run(4, work_plain, &plain);
    run(4, work, &plain);                 // expect: type
    run(4, work_plain, &job);             // expect: type
    run_shared(4, work_plain, &plain);
    run_shared(4, work, &job);            // expect: region
    ArenaTemp t = ScratchGet(0, 0);
    copy_in(&job);
    use_job(&job);                        // expect: region
    run(4, work, &job);                   // expect: region
    run(4, work_plain, &plain);
    String8List other = { 0 };
    Job mine = { .arena = t.arena, .out = &other };
    run_shared(4, work, &mine);           // expect: region
    ScratchRelease(t);
}

//@ with_conflict : Arena 'r ptr -> unit
void with_conflict(Arena *arena) {
    String8List list = { 0 };
    Outer outer = { .job = { .arena = arena, .out = &list } };
    ArenaTemp t = ScratchGet(&arena, 1);
    use_job(&outer.job);
    run(4, work, &outer.job);
    ScratchRelease(t);
    ArenaTemp u = ScratchGet(0, 0);
    run(4, work, &outer.job);             // expect: region
    ScratchRelease(u);
}

//@ safe_arena : Arena 'r ptr -> unit where 'r != scratch
void safe_arena(Arena *arena) {
    String8List list = { 0 };
    Job job = { .arena = arena, .out = &list };
    ArenaTemp t = ScratchGet(0, 0);
    run_shared(4, work, &job);
    ScratchRelease(t);
}

//@ look_at_chain : Chain 'r ptr -> unit
void look_at_chain(Chain *chain);
//@ chains : Chain 'r ptr -> unit
void chains(Chain *chain) {
    look_at_chain(chain);
    ArenaTemp t = ScratchGet(0, 0);
    look_at_chain(chain);                 // expect: region
    ScratchRelease(t);
}

global Plain g_plain;
//@ later : Arena 'r ptr -> unit
void later(Arena *arena) {
    Plain plain = { 1 };
    run_later(work_plain, &g_plain);
    run_later(work_plain, &plain);        // expect: region
    Plain *made = PushStruct(arena, Plain);
    run_later(work_plain, made);          // expect: region
}

CBELT_SLICE(PlainSlice, Plain);
CBELT_SLICE(StringSlice, String8);
//@ type StringSlice ('r : region)
//@ type PlainSlice ('r : region)
//@ sorts : PlainSlice 'r -> String8 'a -> unit
void sorts(PlainSlice s, String8 name) {
    sort(s.v, (u32)s.count, by_n);
    sort(s.v, (u32)s.count, by_name);     // expect: type
    sort(&name, 1, by_name);
    sort(&name, 1, by_n);                 // expect: type
}

//@ two_names : unit -> unit
void two_names(void) {
    Known k = { 1 };
    struct hidden_tag *p = &k;
    use_known(p);
    use_tag(&k);
    use_tag(p);
}

//@ sorted_slices : PlainSlice 'r -> StringSlice 'r -> unit
void sorted_slices(PlainSlice s, StringSlice t) {
    PlainSliceSort(s, by_n);
    PlainSliceSort(s, by_name);           // expect: type
    StringSliceSort(t, by_name);
    StringSliceSort(t, by_n);             // expect: type
}

//@ hidden : 'a ptr -> unit
void hidden(void *any) {
    use_job(any);                         // expect: type pointer-cast
    copy_in(any);
    use_job(0); // expect: option
}
