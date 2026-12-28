#include <cbelt.h>

Slice(U32Slice, u32);
Slice(Words, String8);
GrowingArray(WordArray, Words, String8);

String8 greet(Arena *arena, String8 name) {
    return Str8Cat3(arena, Str8Lit("hello, "), name, Str8Lit("!"));
}

U32Slice squares(Arena *arena, usize n) {
    U32Slice s = U32SliceMake(arena, n);
    for (usize i = 0; i < s.count; i++)
        s.v[i] = (u32)(i * i);
    return s;
}

Words words(Arena *arena, String8 text) {
    WordArray found = { 0 };
    while (text.size) {
        String8 word = Str8Eat(&text, ' ');
        if (word.size)
            WordArrayPush(arena, &found, word);
    }
    return WordArrayView(found);
}

String8 list_of(Arena *arena, Words items) {
    ArenaTemp t = ScratchGet(&arena, 1);
    String8List parts = { 0 };
    for (usize i = 0; i < items.count; i++)
        Str8ListPushF(t.arena, &parts, "- %.*s", Str8Expand(items.v[i]));
    String8 text = Str8ListJoin(arena, &parts, Str8Lit("\n"));
    ScratchRelease(t);
    return text;
}

String8 size_line(Arena *arena, String8 name, u64 size) {
    Buf b = BufMake(arena, name.size + 21);
    BufStr(&b, name);
    BufByte(&b, ' ');
    BufU64(&b, size);
    return BufDone(&b);
}

typedef struct {
    u32 count;
    f64 *price COUNTED(count);
} Prices;

void prices_make(Arena *arena, Prices *p, u32 n) {
    MakeCounted(arena, p->price, p->count, n);
}

String8 most_common(Arena *arena, Words items) {
    ArenaTemp t = ScratchGet(&arena, 1);
    Str8HashMap counts = { .arena = t.arena };
    String8 best = Str8Lit("");
    u64 most = 0;
    for (usize i = 0; i < items.count; i++) {
        u64 *n = Str8HashMapAdd(&counts, items.v[i], 0);
        if (n && ++*n > most) {
            most = *n;
            best = items.v[i];
        }
    }
    String8 kept = Str8Copy(arena, best);
    ScratchRelease(t);
    return kept;
}
