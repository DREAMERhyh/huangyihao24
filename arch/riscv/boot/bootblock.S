#include <asm/biosdef.h>
#include <csr.h>

// os size location (os_size could be sectors [p1-task3] or bytes [p1-task4])
.equ os_size_loc, 0x502001fc

// kernel address (move kernel to here, and jmp here to start kernel)
// P4：内核入口改为 0x50202000（0x50201000-0x50202000 给 boot 栈）
.equ kernel, 0x50202000

// BIOS function entry (jump here to use BIOS APIs)
.equ bios_func_entry, 0x50150000

.text
.global main

main:
	// fence on all memory and I/O
	fence
    // a0 is mhartid
	bnez a0, secondary

	// 任务1：调用 BIOS 的 bios_putstr 打印 bootblock 标志串
	//   调用约定：a0 = 字符串首地址，a7 = 功能号，然后跳转到 bios_func_entry
	//   0x50150000 处是一条 ecall + ret，ret 依赖 ra 返回，
	//   用 call(即 jal) 可让汇编器自动填好返回地址 ra
	la    a0, msg
	li    a7, BIOS_PUTSTR
	call  bios_func_entry


	// 任务2：调用 BIOS 的 bios_sd_read 把内核从 SD 卡读入内存
	//   内核占用的扇区数由 createimage 写在镜像偏移 0x1fc 处
	//   （即内存 0x502001fc，位于 bootblock 自己扇区的尾部），这里按无符号半字读出
	//   镜像布局：第 0 扇区 = bootblock，第 1 扇区起 = 内核
	//   加载目标：0x50202000，每个扇区 512 字节
	li    t3, os_size_loc       // t3 = 0x502001fc（扇区数字段地址）
	lhu   t2, 0(t3)             // t2 = 内核占用的扇区数
	li    t0, 1                 // t0 = 起始扇区号（SD 卡第 1 扇区）
	li    t1, kernel            // t1 = 目标内存地址

read_loop:
	beqz  t2, read_done         // 扇区数为 0 则不读（防御性判断）

	move  a0, t1                // a0 = 本次读取的目标内存地址
	li    a1, 1                 // a1 = 每次读 1 个扇区
	move  a2, t0                // a2 = 本次读取的扇区号
	li    a7, BIOS_SDREAD       // a7 = 11
	call  bios_func_entry
	bnez  a0, read_error

	addi  t1, t1, 512           // 下一个扇区的目标地址
	addi  t0, t0, 1             // 下一个扇区号
	addi  t2, t2, -1            // 剩余扇区数减一
	j     read_loop

read_done:

	// 任务5：把镜像布局参数传给内核（内核不直接读 0x50200xxx）。
	//   布局改为【字节级】：kernel.img = 512(boot) + KB(内核) + 1024(AppInfo)，
	//   apps.img 紧接其后；apps 内部各 app 首尾相接、不补到扇区边界。
	//   a0 = 核号。BIOS 调用已经覆盖 a0，在主核路径显式恢复为 0。
	//   a1 = AppInfo 起始字节偏移，a2 = 用户程序数目，a3 = apps 区起始字节偏移。
	li    a0, 0
	li    t3, os_size_loc - 12  // t3 = 0x502001f0
	lwu   a1, 0(t3)            // AppInfo 起始字节偏移
	lhu   a2, 8(t3)            // 用户程序数目（0x502001f8）
	lwu   a3, 4(t3)            // apps 区起始字节偏移（0x502001f4）

	// 主核读盘后和从核收到 IPI 后都先同步本核取指，再执行新装入的内核。
	.balign 4
enter_kernel:
	fence.i
	li    t0, kernel
	jr    t0

	/************************************************************/
secondary:
	/* [2026-10-28 板上修复] 按任务书 §5.1 / 往届标准做法：IPI 唤醒。
	 *   从核先把 stvec 指到 enter_kernel、开 S 态软件中断，然后 wfi；
	 *   主核 send_ipi 后 bbl/u-boot 的 M 态把 MSIP 转发成 S 态软中断，
	 *   从核经 enter_kernel 进入 _boot，a0 仍是 U-Boot 传来的核号。
	 *
	 *   1. 清中断环境（都是 S 态 CSR） */
	csrw  sie, zero
	csrw  sip, zero
	csrci sstatus, 2          /* 清 SR_SIE */

	/*   2. IPI 就绪：允许 S 态软件中断，使用 bootblock 内的入口 */
	lla   t0, enter_kernel
	csrw  stvec, t0
	li    t0, SIE_SSIE
	csrs  sie, t0             /* ② 使能 S 态软件中断（IPI 转发目标） */
	li    t0, SR_SIE
	csrs  sstatus, t0         /* ③ 开 S 态全局中断 */

	/*   3. 独立启动栈（任务书 5.1：主从核栈空间必须相互独立；
	 *   与 head.S 的 SECONDARY_BOOT_STACK 同一字面量）。 */
	li    sp, 0x50301000

	/*   4. 睡眠等 IPI（主核 main 全部初始化完成后 send_ipi）。
	 *   中断到来时硬件经 stvec 直接进内核，不会从这里返回。 */
wait_for_wakeup:
	wfi
	j wait_for_wakeup

read_error:
	lla   a0, read_error_msg
	li    a7, BIOS_PUTSTR
	call  bios_func_entry
stop:
	j stop
	nop

.data

msg: .string "It's Dreamerhyh's bootloader...\n\r"
read_error_msg: .string "Kernel SD read failed.\n\r"

