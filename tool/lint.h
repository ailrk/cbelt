#ifndef LINT_H
#define LINT_H

#include "source.h"

/* docs/rules.md, on every file of the unit that is held to it */
void Lint_Rules(Lint *l);
/* a pointer that knows its count: indexing it is checked */
b32 Lint_IsCounted(CXType t);

#endif /* LINT_H */
