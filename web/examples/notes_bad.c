#include <cbelt.h>

typedef struct { u8 b[32]; } Hash;

typedef struct {
    Hash tree;
    Hash parent;
    String8 message;
} Commit;

Commit read_commit(Arena *arena, Hash id);
u32 count_files(Hash tree);
u32 files_in(Hash commit);

u32 files_in(Hash commit) {
    ArenaTemp t = ScratchGet(0, 0);
    Commit c = read_commit(t.arena, commit);
    if (!c.message.size)
        return 0;                        // expect: own
    u32 files = count_files(commit);     // expect: brand
    ScratchRelease(t);
    return files;
}
