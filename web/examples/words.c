/* The most common words in a text. */
#include <cbelt.h>
#include <cbelt_lib.h>
#include <stdio.h>

typedef struct { String8 text; u64 count; } Word;
Slice(WordSlice, Word);

static b32 is_letter(u8 c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

/* takes the next word off the text. It is empty when there are no more */
static String8 next_word(String8 *text) {
    usize from = 0;
    while (from < text->size && !is_letter(text->str[from]))
        from++;
    usize to = from;
    for (; to < text->size && is_letter(text->str[to]); to++)
        text->str[to] |= 0x20; /* lower case */
    String8 word = Str8Substr(*text, from, to);
    *text = Str8Skip(*text, to);
    return word;
}

static int by_count(void const *a, void const *b) {
    Word const *x = a, *y = b;
    if (x->count != y->count)
        return x->count > y->count ? -1 : 1;
    return Str8Cmp(x->text, y->text);
}

#define CBELT_UNSAFE "fread writes to a bare pointer"
static String8 read_input(Arena *arena) {
    ArenaTemp t = ScratchGet(&arena, 1);
    String8List parts = { 0 };
    u8 buf[4096];
    usize n;
    while ((n = fread(buf, 1, sizeof(buf), stdin)) > 0)
        Str8ListPush(t.arena, &parts, Str8Copy(t.arena, Str8(buf, n)));
    String8 all = Str8ListJoin(arena, &parts, Str8Lit(""));
    ScratchRelease(t);
    return all;
}
#undef CBELT_UNSAFE

int main(void) {
    Arena *arena = ArenaAlloc(GB(1));
    String8 text = read_input(arena);
    Str8HashMap counts = { .arena = arena };
    for (String8 word = next_word(&text); word.size; word = next_word(&text)) {
        u64 *count = Str8HashMapAdd(&counts, word, 0);
        if (count)
            ++*count;
    }

    WordSlice words = WordSliceMake(arena, counts.count);
    for (u32 i = 0; i < words.count; i++)
        words.v[i] = (Word){ .text = counts.items[i].key, .count = counts.items[i].value };
    WordSliceSort(words, by_count);
    WordSlice top = WordSliceSub(words, 0, 5);
    for (usize i = 0; i < top.count; i++)
        printf("%4u %.*s\n", (u32)top.v[i].count, Str8Expand(top.v[i].text));
    ArenaRelease(arena);
    return 0;
}
