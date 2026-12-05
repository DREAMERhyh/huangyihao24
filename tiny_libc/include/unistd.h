#ifndef __UNISTD_H__
#define __UNISTD_H__

#include <stdint.h>
typedef int32_t pid_t;
typedef pid_t pthread_t;

void sys_sleep(uint32_t time);
void sys_yield(void);
void sys_write(char *buff);
void sys_move_cursor(int x, int y);
void sys_reflush(void);
void sys_clear(void);
long sys_get_timebase(void);
long sys_get_tick(void);
int sys_mutex_init(int key);
void sys_mutex_acquire(int mutex_idx);
void sys_mutex_release(int mutex_idx);

/* 任务5：向内核报告本进程"当前跑到哪一格"，内核据此自适应地分配时间片 */
void sys_set_sche_workload(int workload);

/************************************************************/
/* TODO: [P3 task1] ps, getchar */
void sys_ps(void);
int  sys_getchar(void);

/* TODO: [P3 task1] exec, exit, kill waitpid */
#ifdef S_CORE
pid_t  sys_exec(int id, int argc, uint64_t arg0, uint64_t arg1, uint64_t arg2);
#else
pid_t  sys_exec(char *name, int argc, char **argv);
/* P3 任务4：核亲和（taskset）。sys_exec_mask 的第 4 参 = 掩码（0=继承父）；
 *   sys_set_affinity 改已存在进程的掩码，成功返回非 0。 */
pid_t  sys_exec_mask(char *name, int argc, char **argv, uint64_t mask);
int    sys_set_affinity(pid_t pid, uint64_t mask);
#endif

void sys_exit(void);
int  sys_kill(pid_t pid);
int  sys_waitpid(pid_t pid);
pid_t sys_getpid();


/* TODO: [P3 task2] barrier */ 
int  sys_barrier_init(int key, int goal);
void sys_barrier_wait(int bar_idx);
void sys_barrier_destroy(int bar_idx);

/* TODO: [P3 task2] condition */ 
int sys_condition_init(int key);
void sys_condition_wait(int cond_idx, int mutex_idx);
void sys_condition_signal(int cond_idx);
void sys_condition_broadcast(int cond_idx);
void sys_condition_destroy(int cond_idx);

/* TODO: [P3 task2] mailbox */ 
int sys_mbox_open(char * name);
void sys_mbox_close(int mbox_id);
int sys_mbox_send(int mbox_idx, void *msg, int msg_length);
int sys_mbox_recv(int mbox_idx, void *msg, int msg_length);

/* P4：共享内存 */
void* sys_shmpageget(int key);
void sys_shmpagedt(void *addr);

/* P4：线程。sys_pthread_create 返回内核分配的线程号（失败 0）。
 * entry 是用户侧 trampoline（a0=start_routine, a1=arg），负责在用户函数
 * 返回后调用 sys_exit。 */
long sys_pthread_create(void (*entry)(void*, void*),
                        void (*start_routine)(void*), void *arg);
int  sys_pthread_join(pthread_t tid);

/* P5：网卡收发 */
int sys_net_send(void *txpacket, int length);
/* rxbuffer 为每帧预留 2048 字节，pkt_lens 至少有 pkt_num 项。
 * 帧紧密拼接。成功返回总字节数，出错返回 -1。 */
int sys_net_recv(void *rxbuffer, int pkt_num, int *pkt_lens);
/* port 为 50001、58688 或 0（未取走的原始帧）。 */
int sys_net_recv_port(void *rxbuffer, int pkt_num, int *pkt_lens, int port);
/************************************************************/

#endif
