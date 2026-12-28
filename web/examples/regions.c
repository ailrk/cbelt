#include <cbelt.h>

String8 label(Arena *arena, u32 n) {
    ArenaTemp t = ScratchGet(&arena, 1);
    String8 s = Str8F(t.arena, "%u", n);
    ScratchRelease(t);
    return s;    // expect: region region
}
