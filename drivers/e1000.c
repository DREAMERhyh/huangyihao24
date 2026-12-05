#include <e1000.h>
#include <os/lock.h>
#include <os/mm.h>
#include <os/net.h>
#include <os/string.h>
#include <os/time.h>

// E1000 Registers Base Pointer
volatile uint8_t *e1000;  // use virtual memory address

// E1000 Tx & Rx Descriptors
static struct e1000_tx_desc tx_desc_array[TXDESCS] __attribute__((aligned(128)));
static struct e1000_rx_desc rx_desc_array[RXDESCS] __attribute__((aligned(128)));

// E1000 Tx & Rx packet buffer
static char tx_pkt_buffer[TXDESCS][TX_PKT_SIZE] __attribute__((aligned(PAGE_SIZE)));
static char rx_pkt_buffer[RXDESCS][RX_PKT_SIZE] __attribute__((aligned(PAGE_SIZE)));

// Fixed Ethernet MAC Address of E1000
static const uint8_t enetaddr[6] = {0x00, 0x0a, 0x35, 0x00, 0x1e, 0x53};

_Static_assert(sizeof(struct e1000_tx_desc) == 16, "E1000 Tx descriptor size");
_Static_assert(sizeof(tx_desc_array) % 128 == 0, "E1000 TDLEN alignment");
_Static_assert(sizeof(struct e1000_rx_desc) == 16, "E1000 Rx descriptor size");
_Static_assert(sizeof(rx_desc_array) % 128 == 0, "E1000 RDLEN alignment");
_Static_assert(RX_PKT_SIZE == 2048, "E1000 receive buffer size must match RCTL");

static spin_lock_t tx_lock;
static unsigned int tx_tail;
static spin_lock_t rx_lock;
static unsigned int rx_next;
static bool rx_discarding;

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
    /* RAR[0] 由相邻的 RAL0 和 RAH0 组成，最低字节放 MAC 的首字节。 */
    uint32_t ral = (uint32_t)enetaddr[0] | ((uint32_t)enetaddr[1] << 8) |
                   ((uint32_t)enetaddr[2] << 16) | ((uint32_t)enetaddr[3] << 24);
    uint32_t rah = (uint32_t)enetaddr[4] | ((uint32_t)enetaddr[5] << 8) | E1000_RAH_AV;
    e1000_write_reg_array(e1000, E1000_RA, 0, ral);
    e1000_write_reg_array(e1000, E1000_RA, 1, rah);

    for (unsigned int i = 0; i < RXDESCS; ++i) {
        rx_desc_array[i] = (struct e1000_rx_desc){
            .addr = kva2pa((uintptr_t)rx_pkt_buffer[i]),
        };
    }
    local_flush_dcache();

    uintptr_t ring_pa = kva2pa((uintptr_t)rx_desc_array);
    e1000_write_reg(e1000, E1000_RDBAL, (uint32_t)ring_pa);
    e1000_write_reg(e1000, E1000_RDBAH, (uint32_t)(ring_pa >> 32));
    e1000_write_reg(e1000, E1000_RDLEN, sizeof(rx_desc_array));
    e1000_write_reg(e1000, E1000_RDH, 0);
    e1000_write_reg(e1000, E1000_RDT, RXDESCS - 1);
    rx_next = 0;
    rx_discarding = false;
    e1000_write_reg(e1000, E1000_RCTL, E1000_RCTL_EN | E1000_RCTL_BAM |
                    E1000_RCTL_SZ_2048 | E1000_RCTL_SECRC | E1000_RCTL_RDMTS_HALF);
    e1000_write_reg(e1000, E1000_IMS, E1000_IMS_RXDMT0);
}

/**
 * e1000_init - Initialize e1000 device and descriptors
 **/
void e1000_init(void)
{
    spin_lock_init(&tx_lock);
    spin_lock_init(&rx_lock);

    /* Reset E1000 Tx & Rx Units; mask & clear all interrupts */
    e1000_reset();

    /* Configure E1000 Tx Unit */
    e1000_configure_tx();

    /* Configure E1000 Rx Unit */
    e1000_configure_rx();
}

/* 调用者持有 tx_lock。预留一个槽位，避免写入 TDT 后与 TDH 相等。 */
static bool tx_has_space(void)
{
    const volatile struct e1000_tx_desc *ring = tx_desc_array;
    unsigned int next = (tx_tail + 1) % TXDESCS;
    local_flush_dcache();
    return (ring[tx_tail].status & E1000_TXD_STAT_DD) &&
           (ring[next].status & E1000_TXD_STAT_DD);
}

bool e1000_tx_ready(void)
{
    spin_lock_acquire(&tx_lock);
    bool ready = tx_has_space();
    spin_lock_release(&tx_lock);
    return ready;
}

/* 成功提交返回字节数，发送环满返回 0，设备或用户输入有误返回 -1。 */
int e1000_transmit(const void *txpacket, int length)
{
    if (!e1000 || !txpacket || length < (int)sizeof(struct ethhdr) || length > TX_PKT_SIZE)
        return -1;

    int result = 0;
    spin_lock_acquire(&tx_lock);

    if (!tx_has_space())
        goto out;

    unsigned int slot = tx_tail;
    if (!copy_from_user(tx_pkt_buffer[slot], txpacket, (size_t)length)) {
        result = -1;
        goto out;
    }

    struct e1000_tx_desc *desc = &tx_desc_array[slot];
    desc->length = (uint16_t)length;
    desc->cmd = E1000_TXD_CMD_EOP | E1000_TXD_CMD_IFCS | E1000_TXD_CMD_RS;
    desc->status = 0;
    local_flush_dcache();
    tx_tail = (slot + 1) % TXDESCS;
    e1000_write_reg(e1000, E1000_TDT, tx_tail);
    result = length;
out:
    spin_lock_release(&tx_lock);
    return result;
}

bool e1000_rx_ready(void)
{
    spin_lock_acquire(&rx_lock);
    const volatile struct e1000_rx_desc *desc = &rx_desc_array[rx_next];
    local_flush_dcache();
    bool ready = (desc->status & E1000_RXD_STAT_DD) != 0;
    spin_lock_release(&rx_lock);
    return ready;
}

/**
 * e1000_poll - Receive packet through e1000 net device
 * @param rxbuffer - 内核态帧缓冲区，至少 RX_PKT_SIZE 字节
 * @return 有效帧的字节数。空环返回 0，丢弃异常描述符或设备不可用返回 -1。
 **/
int e1000_poll(void *rxbuffer)
{
    if (!e1000)
        return -1;

    int received = 0;
    spin_lock_acquire(&rx_lock);

    unsigned int slot = rx_next;
    volatile struct e1000_rx_desc *desc = &rx_desc_array[slot];
    local_flush_dcache();
    uint8_t status = desc->status;
    if (!(status & E1000_RXD_STAT_DD))
        goto out;
    rmb();

    /* 普通以太网帧装在一个 2048 字节的缓冲区里。遇到分片时整帧丢弃。 */
    bool end_of_packet = (status & E1000_RXD_STAT_EOP) != 0;
    uint16_t length = desc->length;
    uint8_t frame_errors = E1000_RXD_ERR_CE | E1000_RXD_ERR_SE | E1000_RXD_ERR_SEQ |
                           E1000_RXD_ERR_CXE | E1000_RXD_ERR_RXE;
    if (end_of_packet && !rx_discarding && !(desc->errors & frame_errors) &&
        length >= sizeof(struct ethhdr) && length <= RX_PKT_SIZE) {
        memcpy(rxbuffer, rx_pkt_buffer[slot], length);
        received = length;
    } else {
        received = -1;
    }
    rx_discarding = !end_of_packet;

    /* 清掉硬件回写的字段，在推进尾指针之前归还描述符。 */
    *desc = (struct e1000_rx_desc){ .addr = desc->addr };
    local_flush_dcache();
    e1000_write_reg(e1000, E1000_RDT, slot);
    rx_next = (slot + 1) % RXDESCS;
out:
    spin_lock_release(&rx_lock);
    return received;
}
