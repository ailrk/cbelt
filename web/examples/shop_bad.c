#include <cbelt.h>

typedef struct { u32 n; } Id;
Slice(Ids, Id);

Ids find_orders(Arena *arena, Id customer);
u32 order_price(Id order);
u32 last_order_price(Id customer);

u32 last_order_price(Id customer) {
    ArenaTemp t = ScratchGet(0, 0);
    Ids orders = find_orders(t.arena, customer);
    if (!orders.count)
        return 0;                         // expect: own
    u32 price = order_price(customer);    // expect: brand
    ScratchRelease(t);
    return price;
}
