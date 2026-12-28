#ifndef REGION_H
#define REGION_H

/*
 * Where things live.
 *
 * An origin is a place that comes to an end as a whole: a scratch scope, what
 * a function's 'r stands for, a function's own variables; static never does.
 * A region is an origin, or, for a local variable, the set of all origins of
 * what is put in it.
 */

#include "source.h"

#define CBELT_UNSAFE "libclang's interface"

typedef enum {
    Origin_Static,
    Origin_Param, /* the 'r of the function being checked: it outlives the function, and no more is known */
    Origin_Scope, /* made by a call whose result is own */
    Origin_Stack, /* the function's variables */
} OriginKind;

typedef struct Origin Origin;
typedef struct OriginSet OriginSet;
typedef struct Region Region;

struct Origin {
    OriginKind kind;
    String8 name;      /* Origin_Param */
    u32 line;          /* Origin_Scope: of the call */
    u32 order;         /* Origin_Scope: in the text; a later one is given up first */
    b32 scratch;       /* it is known to be scratch */
    b32 no_scratch;    /* it is known not to be */
    Region *apart;     /* these it is known not to share memory with */
    OriginSet *holds;  /* origins that what lives here points into */
    OriginSet *within; /* it was given to something that lives there: it lasts as long */
    b32 fresh;         /* memory of its own, on top of nothing */
};

struct OriginSet {
    OriginSet *next;
    Origin *origin;
};

struct Region {
    Origin *is; /* 0: open */
    Region *same;
    OriginSet *set;
};

Region *Region_New(Arena *arena);
Region *Region_Of(Arena *arena, Origin *origin);
Region *Region_Known(Region *r);
/* origins, one after the other; for one that is known, itself */
OriginSet *Region_Origins(Arena *arena, Region *r);
b32 Region_Has(OriginSet *set, Origin *origin);
/* true if it wasn't in */
b32 Region_Add(Arena *arena, OriginSet **set, Origin *origin);
/* What lives in one is gone when the other is: itself, or what it points into. kept:
 * or what it was given to */
b32 Region_DiesWith(Origin *origin, Origin *gone, b32 kept);
String8 Region_Said(Arena *arena, Origin *origin);
/* what lives in `origin` is owned by something in `by` from now on */
void Region_Keep(Arena *arena, Origin *origin, Origin *by);
/* may something in `from` go where something in `to` is wanted? */
b32 Region_Outlives(Origin *from, Origin *to);

#undef CBELT_UNSAFE

#endif /* REGION_H */
