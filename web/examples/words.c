/* Counts the words of its input and prints the most common ones. */
#include <cbelt.h>
#include <cbelt_lib.h>
#include <stdio.h>

typedef struct { String8 text; u32 count; } Word;
CBELT_SLICE(WordSlice, Word);
CBELT_ARRAY(WordArray, WordSlice, Word);
CBELT_SLICE(Slots, u32);

/* slots: for each hash, 1 + the word's place in words. 0 is an empty slot */
typedef struct { Arena *arena; WordArray words; Slots slots; } Table;

internal usize find_slot(Table const *t, String8 text) {
    usize at = Str8Hash(text) % t->slots.count;
    for (;; at = (at + 1) % t->slots.count) {
        u32 place = t->slots.v[at];
        if (!place || Str8Match(t->words.v[place - 1].text, text))
            return at;
    }
}

internal void grow(Table *t) {
    t->slots = SlotsMake(t->arena, Max(t->slots.count * 2, 64));
    for (u32 i = 0; i < t->words.count; i++)
        t->slots.v[find_slot(t, t->words.v[i].text)] = i + 1;
}

internal void count_word(Table *t, String8 text) {
    if (t->words.count * 2 >= t->slots.count)
        grow(t);
    usize at = find_slot(t, text);
    if (!t->slots.v[at]) {
        WordArrayPush(t->arena, &t->words, (Word){ .text = text });
        t->slots.v[at] = (u32)t->words.count;
    }
    t->words.v[t->slots.v[at] - 1].count++;
}

internal b32 is_letter(u8 c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

/* takes the next word off the text. It is empty when there are no more */
internal String8 next_word(String8 *text) {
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

internal int by_count(void const *a, void const *b) {
    Word const *x = a, *y = b;
    if (x->count != y->count)
        return x->count > y->count ? -1 : 1;
    return Str8Cmp(x->text, y->text);
}

#define CBELT_UNSAFE "fread writes to a bare pointer"
internal String8 read_input(Arena *arena) {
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
    Table table = { .arena = arena };
    String8 text = read_input(arena);
    for (String8 word = next_word(&text); word.size; word = next_word(&text))
        count_word(&table, word);

    WordSlice words = WordArrayView(table.words);
    WordSliceSort(words, by_count);
    WordSlice top = WordSliceSub(words, 0, 5);
    for (usize i = 0; i < top.count; i++)
        printf("%4u %.*s\n", top.v[i].count, Str8Expand(top.v[i].text));
    ArenaRelease(arena);
    return 0;
}
