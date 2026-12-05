#include <common.h>
#include <asm.h>
#include <asm/unistd.h>
#include <os/loader.h>
#include <os/irq.h>
#include <os/sched.h>
#include <os/smp.h>
#include <os/lock.h>
#include <os/kernel.h>
#include <os/task.h>
#include <os/string.h>
#include <os/mm.h>
#include <os/ioremap.h>
#include <os/net.h>
#include <os/time.h>
#include <sys/syscall.h>
#include <screen.h>
#include <e1000.h>
#include <plic.h>
#include <printk.h>
#include <assert.h>
#include <type.h>
#include <csr.h>

// bootblock 经 head.S 传来的引导参数（任务5 起为【字节】语义）：
//   a1 = AppInfo 起始字节偏移，a2 = 用户程序数目，a3 = apps 区起始字节偏移
//   定义见 task.h；赋值在 head.S 清完 BSS 后完成
uint64_t boot_appinfo_off;
uint64_t boot_appnum;
uint64_t boot_apps_base_off;

// Task info array
task_info_t tasks[TASK_MAXNUM];

// 镜像里记录的用户程序数目（createimage 写在镜像偏移 0x1f8）
int task_num = 0;

static void init_jmptab(void)
{
    typedef long (*jmptab_entry_t)();
    jmptab_entry_t volatile *jmptab = (jmptab_entry_t volatile *)KERNEL_JMPTAB_BASE;

    jmptab[CONSOLE_PUTSTR]  = (long (*)())port_write;
    jmptab[CONSOLE_PUTCHAR] = (long (*)())port_write_ch;
    jmptab[CONSOLE_GETCHAR] = (long (*)())port_read_ch;
    jmptab[SD_READ]         = (long (*)())sd_read;
    jmptab[SD_WRITE]        = (long (*)())sd_write;
    jmptab[QEMU_LOGGING]    = (long (*)())qemu_logging;
    jmptab[SET_TIMER]       = (long (*)())set_timer;
    jmptab[READ_FDT]        = (long (*)())read_fdt;
    jmptab[MOVE_CURSOR]     = (long (*)())screen_move_cursor;
    jmptab[PRINT]           = (long (*)())printk;
    jmptab[MUTEX_INIT]      = (long (*)())do_mutex_lock_init;
    jmptab[MUTEX_ACQ]       = (long (*)())do_mutex_lock_acquire;
    jmptab[MUTEX_RELEASE]   = (long (*)())do_mutex_lock_release;
    jmptab[SCREEN_REFLUSH]  = (long (*)())screen_reflush;
}

static void init_task_info(void)
{
    // 任务5：从 AppInfo 区读出 task_info_t 数组，填进 tasks[]。
    //   位置与数量来自 bootblock 传参（head.S 已存进 boot_appinfo_off /
    //   boot_appnum），不再直接读 0x50200xxx。
    //
    //   ★ AppInfo 在镜像里**不按扇区对齐**（字节级紧密排列），而块设备只能
    //   整扇区读、没有偏移参数。所以必须：
    //     ① 算出 AppInfo 落在哪个扇区、扇区内偏移多少；
    //     ② 把"覆盖它的若干个整扇区"读进中转缓冲；
    //     ③ 从缓冲的 offset 处起，拷 APPINFO_BYTES 字节进 tasks[]。
    //   中转缓冲需 3 个扇区：offset ≤ 511，APPINFO_BYTES = 32×32 = 1024，
    //   故 offset + 1024 ≤ 1535 < 1536。
    static uint8_t appinfo_buf[3 * SECTOR_SIZE]
        __attribute__((aligned(SECTOR_SIZE)));

    task_num = (int)boot_appnum;

    if (task_num <= 0 || task_num > TASK_MAXNUM) {
        task_num = 0;
        return;
    }

    uint32_t start  = (uint32_t)boot_appinfo_off;
    uint32_t sector = start / SECTOR_SIZE;              // 从哪块开始读
    uint32_t offset = start % SECTOR_SIZE;              // 块内偏移多少
    uint32_t need   = NBYTES2SEC(offset + APPINFO_BYTES);   // 要读几块

    if (need > sizeof(appinfo_buf) / SECTOR_SIZE) {     // 防御（不会发生）
        task_num = 0;
        return;
    }

    if (bios_sd_read((unsigned)kva2pa((uintptr_t)appinfo_buf), need,
                     sector) != 0) {
        task_num = 0;
        return;
    }

    // 只拷"有内容的那几行"（task_num × 32 字节），从缓冲的 offset 处起
    memcpy((void *)tasks, (const void *)(appinfo_buf + offset),
           (size_t)task_num * sizeof(task_info_t));
}

/************************************************************/
static void init_pcb(void)
{
    // TODO: [p2-task1] initialize 'current_running'
    // 内核自己也得有个 PCB：调度、屏幕光标等都是经由 current_running 访问的。
    //   pid0 是内核的空转任务，初始置 RUNNING 只为对齐 current_running；它不参与
    //   轮转、也不进就绪队列，只在就绪队列为空时被拎回来怠速（睡眠唤醒靠它的时钟中断）。
    //   P3 任务3：pid0_pcb 每核一份，主核用 [0]；core_running[] 同步登记。
    current_running = &pid0_pcb[0];
    core_running[0] = &pid0_pcb[0];
    pid0_pcb[0].status = TASK_RUNNING;

    /* P4：idle 任务只在内核空间跑，页表就是内核根页表。 */
    for (int c = 0; c < NR_CPUS; ++c)
        pid0_pcb[c].pgdir = pa2kva(PGDIR_PA);

    // P3 任务1：内核初始化完成后，直接启动 shell，让它作为 pid 号为 1 的
    //   第一个用户态进程（任务书约定）。shell 负责从串口读命令、用 exec
    //   启动所有其余任务——内核不再提供"选任务"的交互界面。
    pid_t shell_pid = do_exec("shell", 0, 0, 0);   /* 掩码 0 = 继承 idle 的全核掩码 */
    assert(shell_pid == 1);
}

static void init_syscall(void)
{
    // TODO: [p2-task3] initialize system call table.
    // 把系统调用号映射到内核函数上（用户侧 invoke_syscall 用 a7 传号）
    syscall[SYSCALL_SLEEP]        = (long (*)())do_sleep;
    syscall[SYSCALL_YIELD]        = (long (*)())do_scheduler;
    syscall[SYSCALL_WRITE]        = (long (*)())screen_write_user;
    syscall[SYSCALL_CURSOR]       = (long (*)())screen_move_cursor;
    syscall[SYSCALL_REFLUSH]      = (long (*)())screen_reflush;
    syscall[SYSCALL_CLEAR]        = (long (*)())screen_clear;
    syscall[SYSCALL_GET_TIMEBASE] = (long (*)())get_time_base;
    syscall[SYSCALL_GET_TICK]     = (long (*)())get_ticks;
    syscall[SYSCALL_LOCK_INIT]    = (long (*)())do_mutex_lock_init;
    syscall[SYSCALL_LOCK_ACQ]     = (long (*)())do_mutex_lock_acquire;
    syscall[SYSCALL_LOCK_RELEASE] = (long (*)())do_mutex_lock_release;
    syscall[SYSCALL_SET_WORKLOAD] = (long (*)())do_set_sche_workload;

    // P3 任务2：barrier / condition / mailbox 三类同步原语
    //   （内核实现见 kernel/locking/lock.c，用户侧封装见 tiny_libc/syscall.c）
    syscall[SYSCALL_BARR_INIT]       = (long (*)())do_barrier_init;
    syscall[SYSCALL_BARR_WAIT]       = (long (*)())do_barrier_wait;
    syscall[SYSCALL_BARR_DESTROY]    = (long (*)())do_barrier_destroy;
    syscall[SYSCALL_COND_INIT]       = (long (*)())do_condition_init;
    syscall[SYSCALL_COND_WAIT]       = (long (*)())do_condition_wait;
    syscall[SYSCALL_COND_SIGNAL]     = (long (*)())do_condition_signal;
    syscall[SYSCALL_COND_BROADCAST]  = (long (*)())do_condition_broadcast;
    syscall[SYSCALL_COND_DESTROY]    = (long (*)())do_condition_destroy;
    syscall[SYSCALL_MBOX_OPEN]       = (long (*)())do_mbox_open;
    syscall[SYSCALL_MBOX_CLOSE]      = (long (*)())do_mbox_close;
    syscall[SYSCALL_MBOX_SEND]       = (long (*)())do_mbox_send;
    syscall[SYSCALL_MBOX_RECV]       = (long (*)())do_mbox_recv;

    // P3 任务1：进程管理 + 终端
    syscall[SYSCALL_EXEC]         = (long (*)())do_exec;
    syscall[SYSCALL_EXIT]         = (long (*)())do_exit;
    syscall[SYSCALL_KILL]         = (long (*)())do_kill;
    syscall[SYSCALL_WAITPID]      = (long (*)())do_waitpid;
    syscall[SYSCALL_PS]           = (long (*)())do_process_show;
    syscall[SYSCALL_GETPID]       = (long (*)())do_getpid;
    syscall[SYSCALL_READCH]       = (long (*)())do_getchar;

    // P3 任务4：taskset -p（改进程核亲和掩码）
    syscall[SYSCALL_TASKSET]      = (long (*)())do_taskset_p;

    // P4：共享内存 + 线程
    syscall[SYSCALL_SHM_GET]        = (long (*)())shm_page_get;
    syscall[SYSCALL_SHM_DT]         = (long (*)())shm_page_dt;
    syscall[SYSCALL_PTHREAD_CREATE] = (long (*)())do_pthread_create;
    syscall[SYSCALL_PTHREAD_JOIN]   = (long (*)())do_pthread_join;

    syscall[SYSCALL_NET_SEND]       = (long (*)())do_net_send;
    syscall[SYSCALL_NET_RECV]       = (long (*)())do_net_recv;
}
/************************************************************/

/* boot_cpu 是 bootblock 经 a0 传入的核号。 */
int main(uint64_t boot_cpu)
{
    /* 当前 PC 和栈已在高地址。切到常驻页表后，本核不再有低地址恒等映射。 */
    set_satp(SATP_MODE_SV39, 0, PGDIR_PA >> NORMAL_PAGE_SHIFT);
    local_flush_tlb_all();

    /* P3 任务3：从核（核号 != 0）走从核路径。
     *   主核已完成全部全局初始化（BSS/任务表/锁/异常/屏幕），从核只做
     *   本核必要设置：陷阱入口、陷阱栈、自己的 idle PCB、第一个时钟，
     *   然后进 idle 循环——时钟中断会把它带进 do_scheduler 开始参与调度。
     *   顺序要点：先关 sie（防 bootblock 阶段的挂起软中断在 stvec 未换前
     *   再 trap 进 _start）、再备 sscratch、再 setup_exception（它开 SIE，
     *   但此刻 sie=0 无中断可来）、备 timer，最后 enable_preempt 放开一切。
     *   ★ 本分支里在给 current_running 赋值【之前】不能调用
     *   get_current_cpu_id()：它现在读的是 current_running->running_cpu，
     *   而此刻 tp 还是 U-Boot 留下的残值。核号用参数 boot_cpu。 */
    if (boot_cpu != 0) {
        asm volatile("csrw sie, zero");
        /* sscratch=0 表示"当前在 S 态"（P4 可重入陷阱帧约定，
         * 见 entry.S 的 SAVE_CONTEXT）。 */
        asm volatile("csrw sscratch, zero");
        setup_exception();              /* stvec = 陷阱入口；sstatus.SIE = 1 */
        /* P4：内核态也要能访问 U 位页面（do_exec 从父进程地址空间拷 argv） */
        asm volatile("csrs sstatus, %0" ::"r"(SR_SUM));
        pid0_pcb[boot_cpu].running_cpu = boot_cpu;   /* 本核 idle 认领本核（路线A） */
        current_running = &pid0_pcb[boot_cpu];
        core_running[boot_cpu] = &pid0_pcb[boot_cpu];
        pid0_pcb[boot_cpu].status = TASK_RUNNING;
        lock_kernel();
        screen_move_cursor(0, 2);
        printk("> [INIT] CPU #%u has entered kernel with VM!\n",
               (unsigned int)boot_cpu);
        printl("[SMP] hart %d idle ready, entering scheduler loop\n",
               boot_cpu);
        bios_set_timer(get_ticks() + TIMER_INTERVAL);
        unlock_kernel();
        enable_preempt();               /* sie 全开：从核时钟开始节拍 */
        while (1)
            asm volatile("wfi");
    }

    // Init jump table provided by kernel and bios(ΦωΦ)
    init_jmptab();

    /* P3 任务3 验收证据（任务书 5.1：两个核都要进入内核 main）。
     *   走 printl（QEMU -D 日志，不依赖 current_running、不会被屏幕覆盖）。
     *   ★ 必须等 init_jmptab 之后：printl 经 call_jmptab(QEMU_LOGGING)
     *   查跳转表，表未填就 jalr 0（踩过）。从核的 printl（见从核路径）
     *   天然安全：主核填表后才写标志唤醒它。
     *   ★ 任务5（路线A）：此处【不能】用 get_current_cpu_id()——它现在读
     *   current_running（tp），而 current_running 要到 init_pcb() 才建立，
     *   此刻 tp 还是 U-Boot 残值（踩过：解引用炸 load access fault）。
     *   核号直接用启动参数 boot_cpu。 */
    printl("[SMP] hart %d entered kernel main\n", boot_cpu);

    /* P4：内核态要访问用户页（exec 拷 name/argv、写子进程用户栈）。
     * 尽早置 SUM；entry.S 已改成 trap 后不再清它。 */
    asm volatile("csrs sstatus, %0" ::"r"(SR_SUM));

    /* P4：初始化物理页分配器/换页管理。必须在任何 allocPage 之前。 */
    paging_init();

    // Init task information from bootblock-passed AppInfo (〃'▽'〃)
    init_task_info();

    // Init SMP（大内核锁 + 从核 idle PCB 的形式初值）(๑•̀ㅂ•́)و✧
    // 必须在 init_pcb() 之前：它创建的 shell 会走 do_exec，细粒度版
    // 的 sched_lock 等域锁这时必须已经初始化（不能靠 BSS 零值碰巧可用）。
    smp_init();

    /* 在 shell 复制内核高半区前，建立两个设备的 MMIO 映射。 */
    uintptr_t ethernet_pa = bios_read_fdt(ETHERNET_ADDR);
    uintptr_t plic_pa = bios_read_fdt(PLIC_ADDR);
    void *plic_mmio = NULL;
    if (ethernet_pa)
        e1000 = ioremap(ethernet_pa, 8 * NORMAL_PAGE_SIZE);
    if (e1000 && plic_pa)
        plic_mmio = ioremap(plic_pa, PLIC_MMIO_SIZE);

    // Init Process Control Blocks |•'-'•) ✧
    init_pcb();
    printk("> [INIT] PCB initialization succeeded.\n");
    printk("> [INIT] SMP initialization succeeded.\n");

    // Read CPU frequency (｡•ᴗ-)_
    time_base = bios_read_fdt(TIMEBASE);

    // Init lock mechanism o(´^｀)o
    init_locks();
    printk("> [INIT] Lock mechanism initialization succeeded.\n");

    // Init interrupt (^_^)
    init_exception();
    printk("> [INIT] Interrupt processing initialization succeeded.\n");

    if (e1000) {
        uint32_t ethernet_irq = plic_init(plic_mmio, bios_read_fdt(NR_IRQS));
        if (ethernet_irq) {
            e1000_init();
            printk("> [INIT] E1000 TX ready.\n");
            printk("> [INIT] E1000 RX ready.\n");
            printk("> [INIT] E1000 IRQ ready (PLIC ID %u).\n", ethernet_irq);
        } else {
            e1000 = NULL;
            printk("> [INIT] E1000 PLIC unavailable.\n");
        }
    } else {
        printk("> [INIT] E1000 MMIO unavailable.\n");
    }

    // Init system call table (0_0)
    init_syscall();
    printk("> [INIT] System call initialized successfully.\n");

    // Init screen (QAQ)
    init_screen();
    printk("> [INIT] SCREEN initialization succeeded.\n");

    /* P4 任务1：双核各自打印一行；从核在它自己的 main 分支里打印。 */
    printk("> [INIT] CPU #%u has entered kernel with VM!\n",
           (unsigned int)boot_cpu);

    // TODO: [p2-task4] Setup timer interrupt and enable all interrupt globally
    // NOTE: The function of sstatus.sie is different from sie's

    // ① 先给时钟装上第一次触发时间，只需要在这里武装一次；之后每次调度
    //    （do_scheduler）都会按下一个任务的时间片重设下一次触发时刻。
    bios_set_timer(get_ticks() + TIMER_INTERVAL);

    // ② sscratch=0：主核当前在 S 态。P4 的陷阱帧约定（entry.S）是
    //    "用户态时 sscratch=内核栈顶，S 态时 sscratch=0"；内核空转时被
    //    时钟打断就直接在当前内核栈上向下压帧，不再需要专用陷阱栈。
    asm volatile("csrw sscratch, zero");

    /* 先发 IPI，再允许时钟调度；此时两个启动路径的固件调用也经大锁串行。 */
    lock_kernel();
    wakeup_other_hart();
    unlock_kernel();
    enable_preempt();

    // Infinite while loop, where CPU stays in a low-power state (QAQQQQQQQQQQQ)
    while (1)
    {
        // 抢占模式下不再需要主动让出 CPU：时钟中断自己会触发 do_scheduler。
        // 这里是内核（pid0）的空转：wfi 睡到下一次中断，醒来后继续参与调度。
        // 注意不能用 do_scheduler() 空转——那会让 pid0 白占一个时间片。
        /* pid0 只在"没别的任务可跑"时才到这里，所以放心睡等时钟；
         * 有任务在跑时它根本不参与轮转（见 do_scheduler）。 */
        asm volatile("wfi");
    }

    return 0;
}
