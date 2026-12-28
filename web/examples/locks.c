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

typedef struct { u8 b[32]; } Hash;
typedef enum { Entry_File, Entry_Dir } EntryKind;
typedef struct { EntryKind kind; Hash id; } Entry;
void walk(Hash tree);

void visit(Entry const *e) {
    walk(e->id);           // expect: brand
    if (e->kind == Entry_Dir)
        walk(e->id);
}
