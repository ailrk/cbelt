/* region.h */
#include "region.h"
#include <cbelt.h>
#include <cbelt_short.h>

#define CBELT_UNSAFE "raw pointers, as in solve.c"

Region *Region_New(Arena *arena) {
    return PushStruct(arena, Region);
}

Region *Region_Of(Arena *arena, Origin *origin) {
    Region *r = Region_New(arena);
    r->is = origin;
    return r;
}

Region *Region_Known(Region *r) {
    while (r->same)
        r = r->same;
    return r;
}

b32 Region_Has(OriginSet *set, Origin *origin) {
    for (OriginSet *s = set; s; s = s->next)
        if (s->origin == origin)
            return b_true;
    return b_false;
}

b32 Region_Add(Arena *arena, OriginSet **set, Origin *origin) {
    if (Region_Has(*set, origin))
        return b_false;
    OriginSet *s = PushStruct(arena, OriginSet);
    s->origin = origin;
    s->next = *set;
    *set = s;
    return b_true;
}

OriginSet *Region_Origins(Arena *arena, Region *r) {
    r = Region_Known(r);
    if (r->is && !r->set)
        Region_Add(arena, &r->set, r->is);
    return r->set;
}

/* what points into a later scope can't be in an earlier one (Region_Outlives),
 * so `holds` only leads to earlier ones, and this ends */
b32 Region_DiesWith(Origin *origin, Origin *gone) {
    if (origin == gone)
        return b_true;
    for (OriginSet *s = origin->holds; s; s = s->next)
        if (Region_DiesWith(s->origin, gone))
            return b_true;
    return b_false;
}

String8 Region_Said(Arena *arena, Origin *origin) {
    switch (origin->kind) {
    case Origin_Static:
        return Str8Lit("static");
    case Origin_Param:
        return origin->name;
    case Origin_Scope:
        return Str8F(arena, "the scope of line %u", origin->line);
    case Origin_Stack:
        return Str8Lit("this function's variables");
    }
    return Str8(0, 0);
}

b32 Region_Outlives(Origin *from, Origin *to) {
    if (from == to || from->kind == Origin_Static)
        return b_true;
    if (to->kind == Origin_Stack)
        return b_true; /* it is held there, and dies with its own */
    if (to->kind != Origin_Scope)
        return b_false;
    return from->kind != Origin_Scope || from->order < to->order;
}
