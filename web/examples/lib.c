#include <cbelt.h>
#include <cbelt_lib.h>

CBELT_SLICE(Sizes, u32);
u32 next_size(void);

usize room_for(u32 size) {
    Assert(size < MB(16));
    u32 most = Min(size, next_size());
    return AlignUpPow2(Clamp(16, most, 4096), 16);
}

u32 largest(Sizes s) {
    u32 most = 0;
    for (usize i = 0; i < s.count; i++)
        most = Max(most, s.v[i]);
    return most;
}

global u8 const g_vowels[] = { 'a', 'e', 'i', 'o', 'u' };

b32 is_vowel(u8 c) {
    for (usize i = 0; i < ArrayCount(g_vowels); i++)
        if (g_vowels[i] == c)
            return b_true;
    return b_false;
}
