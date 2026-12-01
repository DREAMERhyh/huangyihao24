#include <stdint.h>
#include <stdio.h>
#include <unistd.h>
#include <pthread.h>

enum { WORKERS = 2, STACK_WORDS = 256, TOUCH_PAGES = 8 };

typedef struct worker_result {
    int id;
    int bad_word;
} worker_result_t;

static int barrier;
static int start;

static uint64_t stack_value(int worker, int word)
{
    return 0x5420000000000000UL | ((uint64_t)worker << 32) | (uint64_t)word;
}

static void worker(void *argument)
{
    worker_result_t *result = argument;
    int signal;
    while ((signal = __atomic_load_n(&start, __ATOMIC_ACQUIRE)) == 0)
        sys_yield();
    if (signal < 0)
        return;

    volatile uint64_t stack_data[STACK_WORDS];
    for (int i = 0; i < STACK_WORDS; ++i)
        stack_data[i] = stack_value(result->id, i);
    sys_barrier_wait(barrier);

    uintptr_t base = 0x1c000000UL + (uintptr_t)result->id * 0x100000UL;
    for (int i = 0; i < TOUCH_PAGES; ++i) {
        volatile uint64_t *page = (volatile uint64_t *)(base + (uintptr_t)i * 4096);
        page[0] = stack_value(result->id, i);
        sys_yield();
    }
    sys_barrier_wait(barrier);

    for (int i = 0; i < STACK_WORDS; ++i) {
        if (stack_data[i] != stack_value(result->id, i)) {
            result->bad_word = i;
            return;
        }
    }
    result->bad_word = -1;
}

int main(void)
{
    sys_move_cursor(1, 1);
    barrier = sys_barrier_init(0x6721, WORKERS);
    if (barrier < 0) {
        printf("P4 THREADMEM FAIL barrier\n");
        return 1;
    }

    pthread_t threads[WORKERS];
    worker_result_t results[WORKERS] = {{0, 0}, {1, 0}};
    int created = 0;
    for (; created < WORKERS; ++created) {
        pthread_create(&threads[created], worker, &results[created]);
        if (threads[created] <= 0)
            break;
    }
    __atomic_store_n(&start, created == WORKERS ? 1 : -1, __ATOMIC_RELEASE);
    for (int i = 0; i < created; ++i)
        pthread_join(threads[i]);
    sys_barrier_destroy(barrier);

    if (created != WORKERS) {
        printf("P4 THREADMEM FAIL create worker %d\n", created);
        return 1;
    }
    for (int i = 0; i < WORKERS; ++i) {
        if (results[i].bad_word != -1) {
            printf("P4 THREADMEM FAIL worker %d stack word %d\n", i, results[i].bad_word);
            return 1;
        }
    }
    printf("P4 THREADMEM PASS\n");
    return 0;
}
