#ifndef SIG_H
#define SIG_H

/* cbelt's annotations, parsed. No libclang here, and nothing unsafe.
 *
 *   NAME : TYPE [where CLAUSE (, CLAUSE)*]     a function's signature
 *   NAME : TYPE                        a constant's, if there is no `->` in it
 *   unsafe NAME : TYPE [where ...]     the same, but safe code can't call it
 *   kind NAME = NAME (| NAME)*         a closed set of brands; a kind among them is a group
 *   type NAME ('a : KIND)*             what a C type takes; (+'r : region): it only makes things there;
 *                                      (?'k : KIND): some 'k, that a tag in the struct tells
 *   type NAME ('r : region) where 'r != scratch    each signature that takes one says so, too
 *   heap type NAME ...                the same; when it is owned it is itself on the heap, and freed
 *   newtype NAME ('a : KIND)* = NAME (| NAME)* [none NUMBER]   a number with a meaning, a NAME in C;
 *                                      none: the value that is none of them, for `option`
 *   STRUCT.NAME : TYPE under LOCK      only while STRUCT.LOCK is held
 *   STRUCT.NAME : TYPE by type         a table, and the number it is indexed by
 *   OWNER.NAME : TYPE                  a struct's field, or a function's local variable
 *
 *   TYPE    type (-> type)*            the last is the result; `...` may be the last parameter
 *   type    (own | clears | locks | unlocks | locked)? head suffix*  own: whoever gets it must give it up
 *                                                                  clears: what was in it is gone, it stays
 *   head    NAME | struct NAME | enum NAME | 'a | unit | never | ( TYPE )
 *   suffix  ptr | const | option | 'a | ('a : KIND) | NAME     (the last three: arguments, as in Hash commit;
 *                                                             after ptr: the region it points into)
 *   CLAUSE  'a != 'b | 'a != scratch | 'a = scratch
 */

#include <cbelt.h>

typedef enum {
    SigType_Name,   /* name */
    SigType_Var,    /* name, with its quote */
    SigType_Fn,     /* params, inner: the result */
    SigType_Ptr,    /* inner */
    SigType_Const,  /* inner */
    SigType_Option, /* inner */
    SigType_Arg,    /* inner applied to name */
} SigTypeKind;

/* what a call does to a lock: `locks u32 ptr` */
typedef enum {
    SigLock_None,
    SigLock_Locks,
    SigLock_Unlocks,
    SigLock_Locked, /* who calls holds it */
} SigLock;

typedef struct SigType SigType;
struct SigType {
    SigTypeKind kind;
    String8 name;
    String8 bound; /* SigType_Arg: ('k : object), a brand under object */
    SigType *inner;
    SigType *params; /* linked by next */
    SigType *next;
    b32 variadic;
    b32 own;
    b32 clears; /* a parameter: what lives in its regions is gone after the call */
    SigLock lock;
};

typedef enum {
    Sig_Val,
    Sig_Type,
    Sig_Kind,
    Sig_Field,
    Sig_Const,
} SigKind;

/* a type's parameter, or a brand of a kind (then of is empty) */
typedef struct SigParam SigParam;
struct SigParam {
    SigParam *next;
    String8 name; /* a parameter's with its quote */
    String8 of;   /* its kind */
    b32 makes;    /* +'r */
    b32 hidden;   /* ?'k: some 'k. Who uses the type doesn't give it: a field tells */
};

typedef enum {
    Where_Apart,      /* 'a != 'b */
    Where_NotScratch, /* 'a != scratch */
    Where_Scratch,    /* 'a = scratch */
} WhereKind;

typedef struct SigWhere SigWhere;
struct SigWhere {
    SigWhere *next;
    WhereKind kind;
    String8 left, right;
};

typedef struct {
    SigKind kind;
    String8 owner; /* Sig_Field */
    String8 name;
    SigType *type;    /* Sig_Val, Sig_Field, Sig_Const; Sig_Type of a newtype: what it is in C, linked by next */
    SigParam *params; /* Sig_Type, Sig_Kind */
    b32 unsafe;
    b32 on_heap; /* Sig_Type: heap type */
    SigWhere *where;
    SigType *by;   /* Sig_Field: a table is indexed by this newtype */
    String8 under; /* Sig_Field: the lock beside it that must be held */
    String8 none;  /* Sig_Type of a newtype: the number that means none, as written; empty: there is none */
    u64 none_is;
    String8 error; /* empty: it is well formed */
} Sig;

Sig Sig_Parse(Arena *arena, String8 text); /* without the `//@` */

#endif /* SIG_H */
