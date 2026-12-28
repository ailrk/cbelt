#ifndef TELL_H
#define TELL_H

/* What was found, for people or for programs. */

#include "source.h"

typedef enum {
    Tell_Plain,  /* a line each: FILE:LINE:COL: error: WHAT [RULE] */
    Tell_Pretty, /* in colour, with the line of the source it is about */
} TellStyle;

/* pretty in a terminal, unless NO_COLOR is set */
TellStyle Tell_DefaultStyle(void);
/* by file and line; then how much there was */
void Tell_All(Lint *l, TellStyle style);

#endif /* TELL_H */
