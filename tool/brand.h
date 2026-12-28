#ifndef BRAND_H
#define BRAND_H

/* Follows brands and regions through function bodies: a Hash tree does not go
 * where a Hash commit is wanted, and nothing on scratch goes where it would
 * outlive it. Signatures are taken at their word; those of local variables
 * are worked out from what is put in them. */

#include "solve.h"
#include "source.h"

#define CBELT_UNSAFE "libclang's interface"

typedef struct Variable Variable;
struct Variable {
    Variable *next;
    CXCursor decl;
    Ty *type;
};

/* an arena that is handed to a call, or is in what is */
typedef struct ArenaUse ArenaUse;
struct ArenaUse {
    ArenaUse *next;
    CXCursor arg;
    Region *region;
    b32 inside; /* not the argument itself: in a struct, or in an 'a */
};

/* what was found out, for own.c: it knows when a scope ends */
typedef struct {
    Solver *solver;
    Variable *variables;
    ArenaUse *uses;
} BrandFacts;

BrandFacts Brand_Check(Lint *l);

#undef CBELT_UNSAFE

#endif /* BRAND_H */
