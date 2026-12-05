#include <e1000.h>
#include <type.h>
#include <os/sched.h>
#include <os/mm.h>
#include <os/net.h>
#include <os/string.h>
#include <os/list.h>
#include <os/smp.h>

static LIST_HEAD(send_block_queue);
static LIST_HEAD(recv_block_queue);

int do_net_send(void *txpacket, int length)
{
    // TODO: [p5-task3] Call do_block when e1000 transmit queue is full
    // TODO: [p5-task4] Enable TXQE interrupt if transmit queue is full

    return e1000_transmit(txpacket, length);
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
            do_block(&current_running->list, &recv_block_queue);
            length = e1000_poll((void *)(buffer + total));
        }
        if (length < 0 || !copy_to_user((void *)(lengths + i * sizeof(length)),
                                       &length, sizeof(length)))
            return -1;
        total += length;
    }
    return total;
}

void net_wake_rx_pollers(void)
{
    /* 由时钟调度调用，此时持有调度锁或大内核锁。 */
    while (!list_empty(&recv_block_queue))
        do_unblock(recv_block_queue.next);
}

void net_handle_irq(void)
{
    // TODO: [p5-task4] Handle interrupts from network device
}
