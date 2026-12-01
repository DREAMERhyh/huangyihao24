#include <stdint.h>
#include <stdio.h>
#include <unistd.h>

enum { CONTROL_KEY = 0x6741, DATA_KEY = 0x6742, PAGE_WORDS = 4096 / 8 };

typedef struct {
    int ready;
    int stop;
} owner_state_t;

static int owner(owner_state_t *state, int remote_kill)
{
    volatile uint64_t *page = sys_shmpageget(DATA_KEY);
    if (!page) {
        __atomic_store_n(&state->ready, -1, __ATOMIC_RELEASE);
        return 1;
    }
    for (int i = 0; i < PAGE_WORDS; ++i)
        page[i] = 0x6742000000000000UL + (uint64_t)i;
    __atomic_store_n(&state->ready, 1, __ATOMIC_RELEASE);

    /* 保持在另一个核上运行，直到控制进程 kill 或取消本轮。 */
    if (remote_kill)
        while (!__atomic_load_n(&state->stop, __ATOMIC_ACQUIRE))
            ;
    return 0;
}

static int check_case(char *name, owner_state_t *state, int remote_kill)
{
    const char *label = remote_kill ? "KILL" : "NORMAL";
    __atomic_store_n(&state->ready, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&state->stop, 0, __ATOMIC_RELEASE);
    char *args[] = {name, remote_kill ? "kill" : "normal"};
    pid_t pid = sys_exec_mask(name, 2, args, remote_kill ? 0x2 : 0x1);
    if (pid <= 0) {
        printf("P4 SHMEXIT %s FAIL exec\n", label);
        return 0;
    }

    if (remote_kill) {
        long deadline = sys_get_tick() + 5 * sys_get_timebase();
        while (!__atomic_load_n(&state->ready, __ATOMIC_ACQUIRE) &&
               sys_get_tick() < deadline)
            sys_yield();
        if (__atomic_load_n(&state->ready, __ATOMIC_ACQUIRE) != 1 || !sys_kill(pid)) {
            __atomic_store_n(&state->stop, 1, __ATOMIC_RELEASE);
            printf("P4 SHMEXIT KILL FAIL owner or kill\n");
            return 0;
        }
    }
    if (sys_waitpid(pid) != pid || __atomic_load_n(&state->ready, __ATOMIC_ACQUIRE) != 1) {
        printf("P4 SHMEXIT %s FAIL wait or write\n", label);
        return 0;
    }

    /* 控制进程从未映射 DATA_KEY，上一轮 owner 是这里唯一的持有者。 */
    volatile uint64_t *fresh = sys_shmpageget(DATA_KEY);
    if (!fresh) {
        printf("P4 SHMEXIT %s FAIL get data\n", label);
        return 0;
    }
    int word = 0;
    while (word < PAGE_WORDS && fresh[word] == 0)
        ++word;
    uint64_t nonzero = word < PAGE_WORDS ? fresh[word] : 0;
    sys_shmpagedt((void *)fresh);
    if (word != PAGE_WORDS) {
        printf("P4 SHMEXIT %s FAIL word %d value %lx\n", label, word, nonzero);
        return 0;
    }
    printf("P4 SHMEXIT %s PASS\n", label);
    return 1;
}

int main(int argc, char **argv)
{
    owner_state_t *state = sys_shmpageget(CONTROL_KEY);
    if (!state) {
        printf("P4 SHMEXIT FAIL get control\n");
        return 1;
    }
    if (argc > 1)
        return owner(state, argv[1][0] == 'k');

    sys_move_cursor(1, 1);
    if (!sys_set_affinity(sys_getpid(), 0x1)) {
        printf("P4 SHMEXIT FAIL affinity\n");
        sys_shmpagedt(state);
        return 1;
    }
    sys_yield();
    int passed = check_case(argv[0], state, 0) && check_case(argv[0], state, 1);
    sys_shmpagedt(state);
    return passed ? 0 : 1;
}
