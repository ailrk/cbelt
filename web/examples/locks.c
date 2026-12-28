#include <cbelt.h>

void SpinLock(u32 *lock);
void SpinUnlock(u32 *lock);
typedef struct { u32 lock; u64 total; } Stats;

b32 add(Stats *s, u64 n) {
    s->total += n;         // expect: lock
    SpinLock(&s->lock);
    if (!n)
        return 0;          // expect: lock
    s->total += n;
    SpinUnlock(&s->lock);
    return 1;
}

typedef struct { u32 count; } Sem;
typedef struct { Sem *sem; } Permit;
Permit sem_take(Sem *s);
void sem_give(Permit p);

void download(Sem *slots, b32 stop) {
    Permit p = sem_take(slots);
    if (stop)
        return;            // expect: own
    sem_give(p);
}

typedef struct { u32 n; } Id;
typedef enum { Hit_Customer, Hit_Order } HitKind;
typedef struct { HitKind kind; Id id; } Hit;
void show_order(Id order);

void show(Hit const *hit) {
    show_order(hit->id);           // expect: brand
    if (hit->kind == Hit_Order)
        show_order(hit->id);
}
