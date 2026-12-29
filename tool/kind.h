#ifndef KIND_H
#define KIND_H

/* Is what is written whole? Kinds, types and fields as docs/rules.md has them. */

#include "source.h"

#define CBELT_UNSAFE "libclang's interface"

/* before the bodies are looked at */
void Kind_Check(Lint *l);
/* after them: fields and locals nothing was found for */
void Kind_CheckUnused(Lint *l);

SigNode *Kind_FindType(Lint *l, String8 name);
SigNode *Kind_FindConst(Lint *l, String8 name);
/* the field says that it is own */
b32 Kind_IsOwn(SigNode *field);
/* what a type is called, without its pointers and arguments; empty: a function, or an 'a */
String8 Kind_HeadOf(SigType *t);
/* a pointer to it, or a value */
b32 Kind_IsPtr(SigType *t);
SigNode *Kind_FindField(Lint *l, String8 owner, String8 name);
b32 Kind_IsRegion(SigParam *p);
/* IntsPush(&a, x), of HeapArray: a moves. With an arena, IntsPush(arena, &a, x),
 * the old place stays */
b32 Kind_IsHeapPush(String8 name, int args);
/* the place-th of those that are given */
SigParam *Kind_ParamAt(SigNode *type, u32 place);
/* When something of this type ends, does what lies in its `param` end, too? Only if a
 * field of it is own and lies there, or it is an arena */
b32 Kind_Ends(Lint *l, String8 type, String8 param);
/* the same, when what is in a field ends, whoever owns it: `param` is of the struct */
b32 Kind_FieldEnds(Lint *l, SigNode *field, String8 param);
/* a number with a meaning: `newtype` */
b32 Kind_IsNumber(SigNode *type);
/* what the number is in C; 0: not known */
NamedType *Kind_CNumber(Lint *l, SigNode *type);
/* does a value of this type point somewhere? void * and functions aside */
b32 Kind_LivesSomewhere(Lint *l, CXType c);
/* is brand one of the kind's, itself or in a group of it? */
b32 Kind_Holds(Lint *l, String8 kind, String8 brand);
/* the smallest group both are in; empty if there is none */
String8 Kind_GroupOf(Lint *l, String8 a, String8 b);
/* the name a type has in annotations: Commit, for Commit, struct Commit and a
 * typedef of them that has no `type` of its own */
String8 Kind_NameOf(Lint *l, CXType c);
String8 Kind_NameBehind(Lint *l, CXType type); /* of what a pointer points to */

#undef CBELT_UNSAFE

#endif /* KIND_H */
