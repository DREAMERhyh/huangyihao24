#include <pthread.h>
#include <unistd.h>
#include <stdio.h>
#include <stdint.h>
#include <assert.h>

#define PAGE(i) ((volatile unsigned long *)(0x18000000UL + (i) * 4096UL))
static volatile unsigned long *shared;
static int role, barrier;

static void worker(void *arg)
{
    (void)arg;
    sys_barrier_wait(barrier);             // 两个进程的工作线程均已启动
    for (int i = 0; i < 8; ++i) {
        PAGE(i)[0] = (role + 1) * 100 + i;
        PAGE(i)[511] = ~PAGE(i)[0];        // 同时保存页首、页尾
    }
    sys_barrier_wait(barrier);             // 两边都写完，确保制造内存压力
    unsigned long sum = 0;
    for (int i = 7; i >= 0; --i) {
        assert(PAGE(i)[0] == (unsigned long)((role + 1) * 100 + i));
        assert(PAGE(i)[511] == ~PAGE(i)[0]);
        sum += PAGE(i)[0];
    }
    shared[role] = sum;                    // 两个进程分别写共享页的不同位置
    sys_barrier_wait(barrier);
    assert(shared[0] == 828 && shared[1] == 1628);
}                                         // 正常返回，测试线程退出

int main(int argc, char **argv)
{
    role = argc > 1;                       // 父进程为0，子进程为1
    barrier = sys_barrier_init(0x6602, 2);
    shared = sys_shmpageget(0x6601);
    assert(barrier >= 0 && shared != 0);
    shared[role] = 0;
    pid_t child = 0;
    if (!role) {
        char *args[] = {argv[0], "child"};
        child = sys_exec(argv[0], 2, args);
        assert(child > 0);
    }
    pthread_t thread = -1;
    pthread_create(&thread, worker, 0);
    assert(thread != -1);
    pthread_join(thread);
    for (int i = 0; i < 8; ++i)           // 主线程也能读到工作线程分配的页面
        assert(PAGE(i)[0] == (unsigned long)((role + 1) * 100 + i) &&
               PAGE(i)[511] == ~PAGE(i)[0]);
    if (!role) sys_waitpid(child);
    assert(shared[0] == 828 && shared[1] == 1628);
    sys_shmpagedt((void *)shared);
    if (!role) {
        sys_barrier_destroy(barrier);
        printf("P4 MIX PASS\n");
    }
    return 0;
}
