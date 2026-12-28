#include "config.h"
#include <cbelt.h>

int config_start(ConfigToken const *t) {
    return t->start;
}

#ifdef WITH_PARENT
int config_parent(ConfigToken const *t) {
    int parent = t->at; /* an unsigned, and the same meaning */
    return parent ? parent : t->start; /* a byte: wrong */
}
#endif

int main(void) {
    return 0;
}
