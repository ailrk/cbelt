#ifndef SOLVE_H
#define SOLVE_H

/*
 * What goes where, and whether it may.
 *
 * brand.c says what it sees: this type goes there, these two are the same.
 * Nothing is decided until all of it is said, so the order of the lines
 * doesn't matter. Then what is not known (a local variable's brand, the 'k of
 * a call) gets the smallest brand that holds all that goes in, and each thing
 * said is looked at once more: those that don't hold are told.
 *
 * A number is a newtype (Ix node), a plain one, or not known: constants, and
 * what is only counted up from them, may be any.
 */

#include "region.h"
#include "source.h"

#define CBELT_UNSAFE "libclang's interface"

typedef enum {
    Brand_Named, /* commit, or a group: object */
    Brand_Fixed, /* the 'k of the function being checked: some brand under `bound` */
    Brand_Open,  /* not known: solved */
} BrandKind;

typedef struct Brand Brand;
struct Brand {
    BrandKind kind;
    String8 name;
    String8 bound; /* Brand_Fixed: empty for any */
    b32 strict;    /* Brand_Open: the 'k of a call. It is what one of the arguments has, and never a group made up
                    * to hold two of them: else same(commit, tree) would be well typed */
    Brand *same;   /* Brand_Open: it is this one */
    Brand *low;    /* Brand_Open: a named or fixed one that holds all that goes in; 0: nothing does */
};

/* a named type's brands and regions, in the order of its parameters: one of the two is 0 */
typedef struct BrandList BrandList;
struct BrandList {
    BrandList *next;
    Brand *brand;
    Region *region;
    b32 makes; /* +'r: a region that may widen behind a pointer, too */
};

typedef enum {
    Ty_Plain, /* C checks it */
    Ty_Named,
    Ty_Ptr,
    Ty_Number,
    Ty_Open,     /* the 'a of `'a ptr`, in a call */
    Ty_Abstract, /* the function's own 'a: something, and nobody here knows what */
    Ty_Function,
} TyKind;

typedef enum {
    Number_Unknown,
    Number_New, /* a newtype: `is` */
    Number_Plain,
} NumberState;

typedef struct Ty Ty;

typedef struct Number Number;
struct Number {
    b32 open;  /* solved; else it is as written */
    b32 maybe; /* it may be the one that means none: option */
    NumberState state;
    Ty *is;
    Number *same;
};

struct Ty {
    TyKind kind;
    String8 name; /* Ty_Named */
    BrandList *brands;
    Ty *inner;      /* Ty_Ptr; Ty_Open: what it turned out to be, or 0 */
    b32 read_only;  /* Ty_Ptr: to const */
    Region *region; /* Ty_Ptr: what it points into; Ty_Abstract: what arenas in it may be */
    Ty *params;     /* Ty_Function, by next */
    Ty *result;
    Ty *next;
    Number *number; /* Ty_Number */
};

/* `from`, at a cursor, goes where `to` is; what: who wants it */
typedef struct Flow Flow;
struct Flow {
    Flow *next;
    Ty *from, *to;
    CXCursor at;
    String8 what;
    String8 wrong; /* said in place of "wants .. and this is .." */
    b32 failed;
    b32 moves;              /* what is own goes there, and lives there from now on */
    b32 other_type;         /* no such thing at all: seen through void * */
    Origin *lives, *wanted; /* what is wrong with where it lives, if it is */
};

typedef enum {
    Relation_Goes,     /* from may forget: upwards */
    Relation_Same,     /* through a pointer that can be written to */
    Relation_Compared, /* numbers: of one meaning, if both have one */
} Relation;

typedef enum {
    NumberOp_Add,
    NumberOp_Sub,
    NumberOp_Other,
} NumberOpKind;

typedef struct BrandRule BrandRule;
typedef struct RegionRule RegionRule;
typedef struct ScratchRule ScratchRule;
typedef struct NumberRule NumberRule;
typedef struct NumberOp NumberOp;

typedef struct {
    Lint *l;
    Flow *flows, *last_flow;
    BrandRule *brand_rules, *last_brand_rule;
    RegionRule *region_rules, *last_region_rule;
    ScratchRule *scratch_rules;
    NumberRule *number_rules, *last_number_rule;
    NumberOp *number_ops;
} Solver;

Brand *Solve_NewBrand(Solver *s, BrandKind kind, String8 name);
/* its brands by the declaration of its type, all open */
Ty *Solve_NewNamed(Solver *s, String8 name);
Ty *Solve_NewNumber(Solver *s, NumberState state, Ty *is);
Ty *Solve_OpenNumber(Solver *s);
Ty *Solve_Known(Ty *t);
/* what the number of a Ty_Number turned out to be */
Number *Solve_Number(Ty *t);

void Solve_Say(Solver *s, Ty *from, Ty *to, Relation relation, CXCursor at, String8 what);
/* `from` is own, and goes into something that owns it now */
void Solve_Move(Solver *s, Ty *from, Ty *to, CXCursor at, String8 what);
/* a + b and the like: the result's number */
Ty *Solve_Operator(Solver *s, NumberOpKind op, Ty *a, Ty *b, CXCursor at);
/* nothing of `region` may be scratch: 'r != scratch */
void Solve_NoScratch(Solver *s, Region *region, CXCursor at, String8 what);
void Solve_All(Solver *s);
/* all origins of what a type points to */
void Solve_OriginsIn(Solver *s, Ty *t, OriginSet **set);

#undef CBELT_UNSAFE

#endif /* SOLVE_H */
