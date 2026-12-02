#include <pthread.h>
#include <unistd.h>
#include <stdint.h>
#include <stdio.h>

static int lock, barrier;
static volatile long counter;
static volatile uintptr_t stack_lo[2];

static void check(int ok, const char *message)
{
    if (!ok) {
        printf("THREAD FAIL: %s\n", message);
        sys_exit();
        for (;;) {}
    }
}

static int disjoint(uintptr_t a, uintptr_t b, uintptr_t size)
{
    return a + size <= b || b + size <= a;
}

static void worker(void *arg)
{
    long id = (long)arg;
    volatile long guard[32];
    check(id == 0 || id == 1, "wrong argument");
    for (int i = 0; i < 32; ++i) guard[i] = (id + 1) * 1000 + i;
    stack_lo[id] = (uintptr_t)&guard[0];
    sys_barrier_wait(barrier); /* Both arrays have been initialized. */
    sys_barrier_wait(barrier); /* Keep them alive until main checks ranges. */
    for (int n = 0; n < 20; ++n) {
        sys_mutex_acquire(lock);
        long old = counter;
        sys_yield();
        counter = old + 1;
        sys_mutex_release(lock);
        for (int i = 0; i < 32; ++i)
            check(guard[i] == (id + 1) * 1000 + i, "worker stack changed");
    }
    /* Return normally; the thread startup wrapper must handle this. */
}

int main(void)
{
    volatile long guard[32];
    for (int i = 0; i < 32; ++i) guard[i] = 3000 + i;
    lock = sys_mutex_init(0x7701);
    barrier = sys_barrier_init(0x7702, 3);
    check(lock >= 0 && barrier >= 0, "sync initialization");
    pthread_t t[2] = {-1, -1};
    pthread_create(&t[0], worker, (void *)0L);
    check(t[0] != -1, "first create failed");
    pthread_create(&t[1], worker, (void *)1L);
    check(t[1] != -1 && t[0] != t[1], "second create failed");
    sys_barrier_wait(barrier);
    uintptr_t main_lo = (uintptr_t)&guard[0], size = sizeof(guard);
    check(stack_lo[0] && stack_lo[1], "globals not shared");
    check(disjoint(stack_lo[0], stack_lo[1], size) &&
          disjoint(stack_lo[0], main_lo, size) &&
          disjoint(stack_lo[1], main_lo, size), "stack arrays overlap");
    sys_barrier_wait(barrier);
    pthread_join(t[0]);
    pthread_join(t[1]);
    check(counter == 40, "counter incorrect or join returned too early");
    for (int i = 0; i < 32; ++i)
        check(guard[i] == 3000 + i, "main stack changed");
    sys_barrier_destroy(barrier);
    printf("THREAD PASS: counter=40, main survived both returns\n");
    return 0;
}
