#include <e1000.h>
#include <os/lock.h>
#include <os/mm.h>
#include <os/net.h>
#include <os/time.h>

// E1000 Registers Base Pointer
volatile uint8_t *e1000;  // use virtual memory address

// E1000 Tx & Rx Descriptors
static struct e1000_tx_desc tx_desc_array[TXDESCS] __attribute__((aligned(128)));
static struct e1000_rx_desc rx_desc_array[RXDESCS] __attribute__((aligned(16)));

// E1000 Tx & Rx packet buffer
static char tx_pkt_buffer[TXDESCS][TX_PKT_SIZE] __attribute__((aligned(PAGE_SIZE)));
static char rx_pkt_buffer[RXDESCS][RX_PKT_SIZE];

// Fixed Ethernet MAC Address of E1000
static const uint8_t enetaddr[6] = {0x00, 0x0a, 0x35, 0x00, 0x1e, 0x53};

_Static_assert(sizeof(struct e1000_tx_desc) == 16, "E1000 Tx descriptor size");
_Static_assert(sizeof(tx_desc_array) % 128 == 0, "E1000 TDLEN alignment");

static spin_lock_t tx_lock;
static unsigned int tx_tail;

/**
 * e1000_reset - Reset Tx and Rx Units; mask and clear all interrupts.
 **/
static void e1000_reset(void)
{
	/* Turn off the ethernet interface */
    e1000_write_reg(e1000, E1000_RCTL, 0);
    e1000_write_reg(e1000, E1000_TCTL, 0);

	/* Clear the transmit ring */
    e1000_write_reg(e1000, E1000_TDH, 0);
    e1000_write_reg(e1000, E1000_TDT, 0);

	/* Clear the receive ring */
    e1000_write_reg(e1000, E1000_RDH, 0);
    e1000_write_reg(e1000, E1000_RDT, 0);

	/**
     * Delay to allow any outstanding PCI transactions to complete before
	 * resetting the device
	 */
    latency(1);

	/* Clear interrupt mask to stop board from generating interrupts */
    e1000_write_reg(e1000, E1000_IMC, 0xffffffff);

    /* ICR 读后清除。轮询发送在中断屏蔽状态下运行。 */
    (void)e1000_read_reg(e1000, E1000_ICR);
}

/**
 * e1000_configure_tx - Configure 8254x Transmit Unit after Reset
 **/
static void e1000_configure_tx(void)
{
    for (unsigned int i = 0; i < TXDESCS; ++i) {
        tx_desc_array[i] = (struct e1000_tx_desc){
            .addr = kva2pa((uintptr_t)tx_pkt_buffer[i]),
            .status = E1000_TXD_STAT_DD,
        };
    }
    local_flush_dcache();

    uintptr_t ring_pa = kva2pa((uintptr_t)tx_desc_array);
    e1000_write_reg(e1000, E1000_TDBAL, (uint32_t)ring_pa);
    e1000_write_reg(e1000, E1000_TDBAH, (uint32_t)(ring_pa >> 32));
    e1000_write_reg(e1000, E1000_TDLEN, sizeof(tx_desc_array));
    e1000_write_reg(e1000, E1000_TDH, 0);
    e1000_write_reg(e1000, E1000_TDT, 0);
    tx_tail = 0;

    /* 任务书 4.4 给出的 CT 和 COLD 分别从位 4 和位 12 开始。 */
    e1000_write_reg(e1000, E1000_TCTL, E1000_TCTL_EN | E1000_TCTL_PSP |
                    (0x10u << 4) | (0x40u << 12));
}

/**
 * e1000_configure_rx - Configure 8254x Receive Unit after Reset
 **/
static void e1000_configure_rx(void)
{
    /* TODO: [p5-task2] Set e1000 MAC Address to RAR[0] */

    /* TODO: [p5-task2] Initialize rx descriptors */

    /* TODO: [p5-task2] Set up the Rx descriptor base address and length */

    /* TODO: [p5-task2] Set up the HW Rx Head and Tail descriptor pointers */

    /* TODO: [p5-task2] Program the Receive Control Register */

    /* TODO: [p5-task4] Enable RXDMT0 Interrupt */
}

/**
 * e1000_init - Initialize e1000 device and descriptors
 **/
void e1000_init(void)
{
    spin_lock_init(&tx_lock);

    /* Reset E1000 Tx & Rx Units; mask & clear all interrupts */
    e1000_reset();

    /* Configure E1000 Tx Unit */
    e1000_configure_tx();

    /* Configure E1000 Rx Unit */
    e1000_configure_rx();
}

static uint8_t wait_tx_done(const volatile struct e1000_tx_desc *desc)
{
    const uint64_t start = get_ticks();
    const uint64_t timeout = get_time_base() / 10 + 1;  /* 约 100 ms */
    do {
        local_flush_dcache();
        uint8_t status = desc->status;
        if (status & E1000_TXD_STAT_DD)
            return status;
    } while (get_ticks() - start < timeout);
    return 0;
}

/**
 * 从用户页表安全拷贝一帧，轮询 DD。成功返回字节数，失败返回 -1。
 **/
int e1000_transmit(const void *txpacket, int length)
{
    if (!e1000 || length < (int)sizeof(struct ethhdr) || length > TX_PKT_SIZE)
        return -1;

    int result = -1;
    spin_lock_acquire(&tx_lock);

    /* 一次只交给 DMA 一帧。若上次等待超时，先等上次完成再推进尾指针。 */
    unsigned int slot = tx_tail;
    unsigned int last = (slot + TXDESCS - 1) % TXDESCS;
    if (!wait_tx_done(&tx_desc_array[last]) ||
        !copy_from_user(tx_pkt_buffer[slot], txpacket, (size_t)length))
        goto out;

    struct e1000_tx_desc *desc = &tx_desc_array[slot];
    desc->length = (uint16_t)length;
    desc->cmd = E1000_TXD_CMD_EOP | E1000_TXD_CMD_IFCS | E1000_TXD_CMD_RS;
    desc->status = 0;
    local_flush_dcache();
    tx_tail = (slot + 1) % TXDESCS;
    e1000_write_reg(e1000, E1000_TDT, tx_tail);

    uint8_t status = wait_tx_done(desc);
    if (status && !(status & (E1000_TXD_STAT_EC | E1000_TXD_STAT_LC | E1000_TXD_STAT_TU)))
        result = length;
out:
    spin_lock_release(&tx_lock);
    return result;
}

/**
 * e1000_poll - Receive packet through e1000 net device
 * @param rxbuffer - The address of buffer to store received packet
 * @return - Length of received packet
 **/
int e1000_poll(void *rxbuffer)
{
    /* TODO: [p5-task2] Receive one packet and put it into rxbuffer */

    return 0;
}
