#ifndef PLIC_H
#define PLIC_H

#include <type.h>

#define PLIC_E1000_PYNQ_IRQ 3
#define PLIC_E1000_QEMU_IRQ 33
#define MAX_DEVICES        1024

#define PRIORITY_BASE      0
#define PRIORITY_PER_ID    4
#define ENABLE_BASE        0x2000
#define ENABLE_PER_HART    0x80
#define CONTEXT_BASE       0x200000
#define CONTEXT_PER_HART   0x1000
#define CONTEXT_THRESHOLD  0x00
#define CONTEXT_CLAIM      0x04

/* MMIO must cover both possible hart 0 contexts. */
#define PLIC_MMIO_SIZE (CONTEXT_BASE + 2 * CONTEXT_PER_HART)

uint32_t plic_init(void *base, uint32_t nr_irqs);
bool plic_is_ethernet_irq(uint32_t hwirq);
uint32_t plic_claim(void);
void plic_complete(uint32_t hwirq);

#endif // !PLIC_H
