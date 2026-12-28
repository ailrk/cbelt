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

/* above: those on the way here. An arena and what owns it hold each other */
internal b32 dies_with(Origin *origin, Origin *gone, b32 kept, OriginSet *above) {
    if (origin == gone)
        return b_true;
    if (Region_Has(above, origin))
        return b_false;
    OriginSet here = { .next = above, .origin = origin };
    for (OriginSet *s = origin->holds; s; s = s->next)
        if (dies_with(s->origin, gone, kept, &here))
            return b_true;
    for (OriginSet *s = kept ? origin->within : 0; s; s = s->next)
        if (dies_with(s->origin, gone, kept, &here))
            return b_true;
    return b_false;
}

b32 Region_DiesWith(Origin *origin, Origin *gone, b32 kept) {
    return dies_with(origin, gone, kept, 0);
}

void Region_Keep(Arena *arena, Origin *origin, Origin *by) {
    if (origin != by)
        Region_Add(arena, &origin->within, by);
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
    for (OriginSet *s = from->within; s; s = s->next)
        if (s->origin == to || s->origin->kind == Origin_Static)
            return b_true;
    if (to->kind == Origin_Stack)
        return b_true; /* it is held there, and dies with its own */
    if (to->kind != Origin_Scope)
        return b_false;
    return from->kind != Origin_Scope || from->order < to->order;
}
