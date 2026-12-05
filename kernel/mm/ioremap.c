#include <os/ioremap.h>
#include <os/mm.h>

/* 主核在创建首个用户页表前建立 MMIO 映射。 */
static uintptr_t io_base = IO_ADDR_START;

void *ioremap(unsigned long phys_addr, unsigned long size)
{
    const uintptr_t io_end = IO_ADDR_START + NUM_PTE_ENTRY * LARGE_PAGE_SIZE;
    const uintptr_t pa_limit = 1ul << 56;  /* Sv39 的 44 位 PPN 加 12 位页内偏移 */
    const uintptr_t offset = phys_addr & OFFSET_MASK_4K;
    const uintptr_t available = io_end - io_base;
    if (!size || offset >= available || size > available - offset ||
        phys_addr > pa_limit - size)
        return NULL;

    const uintptr_t pa = phys_addr - offset;
    const uintptr_t span = ROUND(size + offset, NORMAL_PAGE_SIZE);
    const uint64_t flags = _PAGE_PRESENT | _PAGE_READ | _PAGE_WRITE |
                           _PAGE_ACCESSED | _PAGE_DIRTY;

    /* 先准备页表路径，再写叶子项，以免失败时留下半段 MMIO 映射。 */
    for (uintptr_t delta = 0; delta < span; delta += NORMAL_PAGE_SIZE) {
        PTE *pte = walk_page_table(io_base + delta, PGDIR_KVA, 1);
        if (!pte || *pte)
            return NULL;
    }
    for (uintptr_t delta = 0; delta < span; delta += NORMAL_PAGE_SIZE) {
        PTE *pte = walk_page_table(io_base + delta, PGDIR_KVA, 0);
        set_pfn(pte, (pa + delta) >> NORMAL_PAGE_SHIFT);
        set_attribute(pte, flags);
    }

    void *mapped = (void *)(io_base + offset);
    io_base += span;
    local_flush_tlb_all();
    return mapped;
}

void iounmap(void *io_addr)
{
    // TODO: [p5-task1] a very naive iounmap() is OK
    // maybe no one would call this function?
}
