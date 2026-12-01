#include <os/task.h>
#include <os/mm.h>
#include <os/string.h>
#include <os/kernel.h>
#include <type.h>

/* P4：加载器不再把 app 拷到固定物理窗口，而是：
 *   ① 从 SD 卡读 app 的 PT_LOAD 数据到内核中转缓冲；
 *   ② 为 [vaddr_entry, vaddr_entry + mem_size) 逐页建用户页表；
 *   ③ 把 byte_size 字节抄进映射后的物理页，其余保持 0（.bss）。
 * apps.img 里只存 PT_LOAD 段数据（createimage 的 write_segment），
 * 本实验每个 app 只有一个 PT_LOAD，所以按顺序拷贝即可。
 */
#define LOAD_STAGING_BYTES 32768
static uint8_t load_staging[LOAD_STAGING_BYTES]
    __attribute__((aligned(SECTOR_SIZE)));

uint64_t load_task_img(const char *taskname, uintptr_t pgdir)
{
    for (int i = 0; i < TASK_MAXNUM; ++i) {
        if (tasks[i].name[0] == '\0')
            continue;
        if (strcmp(tasks[i].name, taskname) != 0)
            continue;

        uint64_t abs_off = boot_apps_base_off + tasks[i].start_byte;
        uint32_t size = tasks[i].byte_size;
        uint32_t mem_size = tasks[i].mem_size;
        uintptr_t va = tasks[i].vaddr_entry;

        if ((va & OFFSET_MASK_4K) || size == 0)
            return 0;
        if (mem_size < size)
            mem_size = size;

        uint32_t staged = 0;
        uint32_t src_off = 0;

        for (uintptr_t done = 0; done < mem_size; done += PAGE_SIZE) {
            if (staged == 0 && done < size) {
                uint64_t pos = abs_off + done;
                src_off = pos % SECTOR_SIZE;
                uint32_t capacity = LOAD_STAGING_BYTES - src_off;
                staged = size - done;
                /* 仅最后一次读取允许截在用户页中间。下一批从新页开始。 */
                if (staged > capacity)
                    staged = ROUNDDOWN(capacity, PAGE_SIZE);
                if (bios_sd_read((unsigned)kva2pa((uintptr_t)load_staging),
                                 NBYTES2SEC(src_off + staged),
                                 pos / SECTOR_SIZE) != 0)
                    return 0;
            }
            uintptr_t kva = alloc_page_helper(va + done, pgdir);
            if (kva == 0)
                return 0;  /* do_exec 回收已经装入的页。 */
            if (staged) {
                uint32_t n = staged < PAGE_SIZE ? staged : PAGE_SIZE;
                memcpy((uint8_t *)kva, load_staging + src_off, n);
                src_off += n;
                staged -= n;
            }
        }

        local_flush_icache_all();
        return (uint64_t)va;
    }

    return 0;
}
