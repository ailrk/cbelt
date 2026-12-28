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
SigNode *Kind_FindField(Lint *l, String8 owner, String8 name);
b32 Kind_IsRegion(SigParam *p);
/* the name a type has in annotations: Commit, for Commit, struct Commit and a
 * typedef of them that has no `type` of its own */
String8 Kind_NameOf(Lint *l, CXType c);

#undef CBELT_UNSAFE

#endif /* KIND_H */
