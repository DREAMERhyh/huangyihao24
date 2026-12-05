// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (C) 2017 SiFive
 * Copyright (C) 2018 Christoph Hellwig
 */

/*
 * This driver implements a version of the RISC-V PLIC with the actual layout
 * specified in chapter 8 of the SiFive U5 Coreplex Series Manual:
 *
 *     https://static.dev.sifive.com/U54-MC-RVCoreIP.pdf
 *
 * The largest number supported by devices marked as 'sifive,plic-1.0.0', is
 * 1024, of which device 0 is defined as non-existent by the RISC-V Privileged
 * Spec.
 */

#include <io.h>
#include <plic.h>

static volatile uint8_t *plic_context;
static uint32_t ethernet_irq;

uint32_t plic_claim(void)
{
    return plic_context ? readl(plic_context + CONTEXT_CLAIM) : 0;
}

void plic_complete(uint32_t hwirq)
{
    /* 先完成设备侧的 ICR 应答，再通知 PLIC 结束这次中断。 */
    mb();
    writel(hwirq, plic_context + CONTEXT_CLAIM);
}

bool plic_is_ethernet_irq(uint32_t hwirq)
{
    return hwirq == ethernet_irq;
}

uint32_t plic_init(void *base, uint32_t nr_irqs)
{
    if (!base || nr_irqs < PLIC_E1000_PYNQ_IRQ || nr_irqs >= MAX_DEVICES)
        return 0;

    /* PYNQ 沿用课程骨架的上下文 0。QEMU 使用 hart 0 的 S 态上下文 1。 */
    bool qemu = nr_irqs >= PLIC_E1000_QEMU_IRQ;
    unsigned int context = qemu ? 1 : 0;
    ethernet_irq = qemu ? PLIC_E1000_QEMU_IRQ : PLIC_E1000_PYNQ_IRQ;
    volatile uint8_t *regs = base;
    volatile uint8_t *enable = regs + ENABLE_BASE + context * ENABLE_PER_HART;
    plic_context = regs + CONTEXT_BASE + context * CONTEXT_PER_HART;

    for (unsigned int word = 0; word <= nr_irqs / 32; ++word) {
        uint32_t bits = word == ethernet_irq / 32 ? 1u << (ethernet_irq % 32) : 0;
        writel(bits, enable + word * sizeof(uint32_t));
    }
    writel(1, regs + PRIORITY_BASE + ethernet_irq * PRIORITY_PER_ID);
    writel(0, plic_context + CONTEXT_THRESHOLD);
    return ethernet_irq;
}
