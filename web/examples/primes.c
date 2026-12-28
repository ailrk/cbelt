/* Counts primes with several threads. Each takes the next range of numbers. */
#include <cbelt.h>
#include <cbelt_lib.h>
#include <pthread.h>
#include <stdio.h>

typedef struct {
    pthread_mutex_t lock;
    u32 next, end;
    u32 found;
} Work;

internal b32 is_prime(u32 n) {
    for (u32 d = 2; d * d <= n; d++)
        if (n % d == 0)
            return b_false;
    return n > 1;
}

internal void *worker(void *arg) {
    Work *w = arg;
    for (;;) {
        pthread_mutex_lock(&w->lock);
        u32 from = w->next;
        w->next = Min(from + 1000, w->end);
        u32 to = w->next;
        pthread_mutex_unlock(&w->lock);
        if (from == to)
            return 0;

        u32 found = 0;
        for (u32 n = from; n < to; n++)
            found += is_prime(n) != 0;

        pthread_mutex_lock(&w->lock);
        w->found += found;
        pthread_mutex_unlock(&w->lock);
    }
}

int main(void) {
    Work w = { .end = 200000 };
    pthread_mutex_init(&w.lock, 0);
    pthread_t threads[4];
    for (u32 i = 0; i < ArrayCount(threads); i++)
        pthread_create(&threads[i], 0, worker, &w);
    for (u32 i = 0; i < ArrayCount(threads); i++)
        pthread_join(threads[i], 0);
    printf("%u primes below %u\n", w.found, w.end);
    return 0;
}
