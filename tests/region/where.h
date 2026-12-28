#ifndef WHERE_H
#define WHERE_H
#include <cbelt.h>
Slice(StrSlice, String8);
GrowingArray(StrArray, StrSlice, String8);
Slice(U32Slice, u32);
Slice(Names, String8);
GrowingArray(NameArray, Names, String8);
typedef struct { String8 name; u32 *counts; u32 n; } Item;
typedef struct { String8 dir; Arena *arena; } Program;
String8 name_of(Arena *arena, u32 n);
void look(String8 s);
void look_at(u32 *p);
u32 count(Item *item);
void on_main(Arena *arena);
String8 longer(String8 a, String8 b);
#endif
