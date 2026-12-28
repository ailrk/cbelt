#include <cbelt.h>

CBELT_SLICE(U32Slice, u32);
CBELT_SLICE(Words, String8);
CBELT_ARRAY(WordArray, Words, String8);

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
