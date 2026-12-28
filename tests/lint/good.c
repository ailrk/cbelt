#include <cbelt.h>
#include <cbelt_short.h>

CBELT_SLICE(U64Slice, u64);
//@ type U64Slice ('r : region)

//@ sum : U64Slice 'r -> u64
internal u64 sum(U64Slice s) {
    u64 t = 0;
    for (usize i = 0; i < s.count; i++)
        t += s.v[i];
    return t;
}

int main(void) {
    ArenaTemp t = ScratchGet(0, 0);
    U64Slice s = U64SliceMake(t.arena, 10);
    for (usize i = 0; i < s.count; i++)
        s.v[i] = i;
    String8List l = { 0 };
    Str8ListPushF(t.arena, &l, "%llu", (unsigned long long)sum(s));
    b32 ok = Str8Match(Str8ListJoin(t.arena, &l, Str8Lit("")), Str8Lit("45"));
    ScratchRelease(t);
    return ok ? 0 : 1;
}
