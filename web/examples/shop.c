#include <cbelt.h>

typedef struct { u32 n; } Id;
Slice(Ids, Id);

Ids find_orders(Arena *arena, Id customer);
u32 order_price(Id order);
u32 last_order_price(Id customer);

u32 last_order_price(Id customer) {
    ArenaTemp t = ScratchGet(0, 0);
    Ids orders = find_orders(t.arena, customer);
    u32 price = orders.count ? order_price(orders.v[orders.count - 1]) : 0;
    ScratchRelease(t);
    return price;
}
