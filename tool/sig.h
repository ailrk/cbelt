#ifndef SIG_H
#define SIG_H

/* cbelt's annotations, parsed. No libclang here, and nothing unsafe.
 *
 *   NAME : TYPE [where ...]            a function's signature
 *   unsafe NAME : TYPE [where ...]     the same, but safe code can't call it
 *   type NAME ...                      (accepted, not used yet)
 *
 *   TYPE    type (-> type)*            the last is the result; `...` may be the last parameter
 *   type    head suffix*
 *   head    NAME | struct NAME | enum NAME | 'a | unit | ( TYPE )
 *   suffix  ptr | const | option | 'a | NAME       (the last two: arguments, as in Hash commit)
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

typedef struct SigType SigType;
struct SigType {
    SigTypeKind kind;
    String8 name;
    SigType *inner;
    SigType *params; /* linked by next */
    SigType *next;
    b32 variadic;
};

typedef enum {
    Sig_Val,
    Sig_Type
} SigKind;

typedef struct {
    SigKind kind;
    String8 name;
    SigType *type; /* Sig_Val */
    b32 unsafe;
    String8 where; /* as written, not looked at yet */
    String8 error; /* empty: it is well formed */
} Sig;

Sig Sig_Parse(Arena *arena, String8 text); /* without the `//@` */

#endif /* SIG_H */
