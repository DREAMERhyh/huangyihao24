#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

enum { CONTROL_KEY = 0x6740, EXIT_LOCK_KEY = 0x6743 };

typedef struct {
    int main_returning;
    int worker_done;
    int worker_sleeping;
    int waiter_started;
    int waiter_result;
    pid_t target;
} test_state_t;

static void worker(void *arg)
{
    test_state_t *state = arg;
    while (!__atomic_load_n(&state->main_returning, __ATOMIC_ACQUIRE))
        sys_yield();
    /* 让主线程先离开，外层 waitpid 必须继续等这一线程。 */
    sys_sleep(2);
    __atomic_store_n(&state->worker_done, 1, __ATOMIC_RELEASE);
}

static void sleeping_worker(void *arg)
{
    test_state_t *state = arg;
    int lock = sys_mutex_init(EXIT_LOCK_KEY);
    /* 主线程持有这把锁，只有其退出路径已经执行，我们才能走到标记处。 */
    sys_mutex_acquire(lock);
    sys_mutex_release(lock);
    __atomic_store_n(&state->worker_sleeping, 1, __ATOMIC_RELEASE);
    for (;;)
        sys_sleep(60);
}

static int wait_for_flag(int *flag)
{
    long deadline = sys_get_tick() + 10 * sys_get_timebase();
    int value;
    while ((value = __atomic_load_n(flag, __ATOMIC_ACQUIRE)) == 0 &&
           sys_get_tick() < deadline)
        sys_yield();
    return value;
}

/* 控制进程负责 kill，独立进程负责 waitpid，超时仍可报告漏唤醒。 */
static int check_killed_group(char *name, test_state_t *state)
{
    char *target_args[] = {name, "sleep"};
    char *waiter_args[] = {name, "wait"};
    pid_t target = sys_exec_mask(name, 2, target_args, 0x1);
    if (target <= 0)
        return 0;
    __atomic_store_n(&state->target, target, __ATOMIC_RELEASE);
    pid_t waiter = sys_exec_mask(name, 2, waiter_args, 0x1);
    int passed = 0;
    if (waiter > 0 && wait_for_flag(&state->worker_sleeping) == 1 &&
        wait_for_flag(&state->waiter_started) == 1) {
        /* 两个子进程同核，留出完整时间片让 worker 进入 sleep、等待者进入 waitpid。 */
        sys_sleep(2);
        if (__atomic_load_n(&state->waiter_result, __ATOMIC_ACQUIRE) == 0 &&
            sys_kill(target) && wait_for_flag(&state->waiter_result) == target)
            passed = 1;
    }
    if (!passed) {
        sys_kill(target);
        if (waiter > 0)
            sys_kill(waiter);
    }
    return passed;
}

int main(int argc, char **argv)
{
    test_state_t *state = sys_shmpageget(CONTROL_KEY);
    if (!state) {
        printf("P4 WAITGROUP FAIL get control\n");
        return 1;
    }
    if (argc > 1 && strcmp(argv[1], "wait") == 0) {
        pid_t target = __atomic_load_n(&state->target, __ATOMIC_ACQUIRE);
        __atomic_store_n(&state->waiter_started, 1, __ATOMIC_RELEASE);
        int result = sys_waitpid(target);
        __atomic_store_n(&state->waiter_result, result ? result : -1, __ATOMIC_RELEASE);
        return 0;
    }
    if (argc > 1 && strcmp(argv[1], "sleep") == 0) {
        int lock = sys_mutex_init(EXIT_LOCK_KEY);
        if (lock < 0) {
            __atomic_store_n(&state->worker_sleeping, -1, __ATOMIC_RELEASE);
            return 1;
        }
        sys_mutex_acquire(lock);
        pthread_t thread;
        pthread_create(&thread, sleeping_worker, state);
        if (thread <= 0)
            __atomic_store_n(&state->worker_sleeping, -1, __ATOMIC_RELEASE);
        return thread <= 0;
    }
    if (argc > 1) {
        pthread_t thread;
        pthread_create(&thread, worker, state);
        if (thread <= 0) {
            __atomic_store_n(&state->main_returning, -1, __ATOMIC_RELEASE);
            return 1;
        }
        __atomic_store_n(&state->main_returning, 1, __ATOMIC_RELEASE);
        return 0;
    }

    sys_move_cursor(1, 1);
    state->main_returning = 0;
    state->worker_done = 0;
    state->worker_sleeping = 0;
    state->waiter_started = 0;
    state->waiter_result = 0;
    char *args[] = {argv[0], "child"};
    pid_t child = sys_exec(argv[0], 2, args);
    if (child <= 0) {
        printf("P4 WAITGROUP FAIL exec\n");
        sys_shmpagedt(state);
        return 1;
    }
    int waited = sys_waitpid(child);
    int returning = __atomic_load_n(&state->main_returning, __ATOMIC_ACQUIRE);
    int done = __atomic_load_n(&state->worker_done, __ATOMIC_ACQUIRE);
    if (waited != child || returning != 1 || !done) {
        printf("P4 WAITGROUP FAIL wait=%d main=%d worker=%d\n", waited, returning, done);
        return 1;
    }
    if (!check_killed_group(argv[0], state)) {
        printf("P4 WAITGROUP FAIL kill or waiter wakeup\n");
        return 1;
    }
    sys_shmpagedt(state);
    printf("P4 WAITGROUP PASS\n");
    return 0;
}
