#ifndef OWN_H
#define OWN_H

/* What is `own` is given up once, on each way through a function, and not used
 * after; nor is what points into it. */

#include "brand.h"

void Own_Check(Lint *l, BrandFacts facts);

#endif /* OWN_H */
