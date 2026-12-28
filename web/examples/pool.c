#include <cbelt.h>

enum { BUF = 4096 };
typedef struct { u32 slot, age; } ClientId;
typedef struct {
    u32 age;        /* odd: in use */
    u32 next_free;  /* slot + 1; 0: none */
    u32 used;
    u8 buf[BUF];
} Client;
CBELT_SLICE(ClientSlice, Client);
CBELT_ARRAY(ClientArray, ClientSlice, Client);
typedef struct { Arena *arena; ClientArray all; u32 free; } Clients;

ClientId client_add(Clients *cs) {
    if (!cs->free) {
        ClientArrayPushInPlace(cs->arena, &cs->all);
        cs->free = (u32)cs->all.count;
    }
    u32 slot = cs->free - 1;
    Client *c = &cs->all.v[slot];
    cs->free = c->next_free;
    c->age++;
    c->used = 0;
    return (ClientId){ slot, c->age };
}
Client *client_get(Clients const *cs, ClientId id) {
    if (id.slot >= cs->all.count || cs->all.v[id.slot].age != id.age)
        return 0;
    return &cs->all.v[id.slot];
}
void client_remove(Clients *cs, ClientId id) {
    Client *c = client_get(cs, id);
    if (!c)
        return;
    c->age++;
    c->next_free = cs->free;
    cs->free = id.slot + 1;
}
u32 bytes_waiting(Clients const *cs, ClientId id) {
    return client_get(cs, id)->used;    // expect: option
}
