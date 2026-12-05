#include <io.h>
#include <e1000.h>
#include <type.h>
#include <os/sched.h>
#include <os/mm.h>
#include <os/net.h>
#include <os/list.h>
#include <os/smp.h>
#include <os/time.h>

static LIST_HEAD(send_block_queue);
static LIST_HEAD(recv_block_queue);
static uint64_t rx_timeout;

int do_net_send(void *txpacket, int length)
{
    int result;
    while ((result = e1000_transmit(txpacket, length)) == 0) {
        FINE_LOCK(&sched_lock);
        if (e1000_tx_ready()) {
            FINE_UNLOCK(&sched_lock);
        } else {
            /* IRQ 处理也持调度锁。重查、使能和入队之间不会丢唤醒。 */
            e1000_write_reg(e1000, E1000_IMS, E1000_IMS_TXQE);
            do_block_locked(&current_running->list, &send_block_queue);
        }
    }
    return result;
}

int do_net_recv(void *rxbuffer, int pkt_num, int *pkt_lens)
{
    if (!rxbuffer || !pkt_lens || pkt_num <= 0 || pkt_num > INT32_MAX / RX_PKT_SIZE)
        return -1;

    uintptr_t buffer = (uintptr_t)rxbuffer;
    uintptr_t lengths = (uintptr_t)pkt_lens;
    int total = 0;
    for (int i = 0; i < pkt_num; ++i) {
        int length = e1000_poll((void *)(buffer + total));
        while (length == 0) {
            FINE_LOCK(&sched_lock);
            if (e1000_rx_ready())
                FINE_UNLOCK(&sched_lock);
            else
                do_block_locked(&current_running->list, &recv_block_queue);
            length = e1000_poll((void *)(buffer + total));
        }
        if (length < 0 || !copy_to_user((void *)(lengths + i * sizeof(length)),
                                       &length, sizeof(length)))
            return -1;
        total += length;
    }
    return total;
}

static void wake_waiters(list_head *queue)
{
    while (!list_empty(queue))
        do_unblock(queue->next);
}

static void e1000_handle_txqe(void)
{
    e1000_write_reg(e1000, E1000_IMC, E1000_IMC_TXQE);
    wake_waiters(&send_block_queue);
}

static void e1000_handle_rxdmt0(void)
{
    rx_timeout = 0;
    wake_waiters(&recv_block_queue);
}

/* RXDMT0 只在跨过半环阈值时触发。少量已到的帧等一个时钟间隔再交付。 */
void net_check_rx_timeout(void)
{
    if (list_empty(&recv_block_queue) || !e1000_rx_ready()) {
        rx_timeout = 0;
        return;
    }
    uint64_t now = get_ticks();
    if (!rx_timeout) {
        rx_timeout = now + TIMER_INTERVAL;
    } else if (now >= rx_timeout) {
        rx_timeout = 0;
        wake_waiters(&recv_block_queue);
    }
}

void net_handle_irq(void)
{
    if (!e1000)
        return;
    FINE_LOCK(&sched_lock);
    uint32_t causes = e1000_read_reg(e1000, E1000_ICR);
    if (causes & E1000_ICR_TXQE)
        e1000_handle_txqe();
    if (causes & E1000_ICR_RXDMT0)
        e1000_handle_rxdmt0();
    FINE_UNLOCK(&sched_lock);
}
