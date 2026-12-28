#include "apart.h"
#include <cbelt.h>

static u32 apart_static(void) {
    return 1;
}

int main(void) {
    apart_plain(apart_static());
    apart_wrong((u32)apart_long(0, 1));
    apart_none();
    return 0;
}
