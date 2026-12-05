#include <io.h>
#include <e1000.h>
#include <type.h>
#include <os/sched.h>
#include <os/mm.h>
#include <os/net.h>
#include <os/list.h>
#include <os/smp.h>
#include <os/string.h>
#include <os/time.h>

enum rx_queue_id {
    RX_RAW,
    RX_PORT_50001,
    RX_PORT_58688,
    RX_QUEUE_COUNT
};

struct rx_frame {
    uint64_t sequence;
    int length;
    uint8_t data[RX_PKT_SIZE];
};

struct rx_queue {
    unsigned int head;
    unsigned int count;
    struct rx_frame frames[RXDESCS];
};

static LIST_HEAD(send_block_queue);
static LIST_HEAD(recv_block_queue);
static LIST_HEAD(recv_50001_queue);
static LIST_HEAD(recv_58688_queue);

static list_head *const rx_waiters[RX_QUEUE_COUNT] = {
    [RX_RAW] = &recv_block_queue,
    [RX_PORT_50001] = &recv_50001_queue,
    [RX_PORT_58688] = &recv_58688_queue
};

/* 分队列限制每类流量的占用，避免一个端口耗尽另一个端口的空间。 */
static struct rx_queue rx_queues[RX_QUEUE_COUNT];
static uint8_t rx_buffer[RX_PKT_SIZE];
static uint64_t rx_sequence;
static uint64_t rx_timeout;

static void wake_waiters(list_head *queue)
{
    while (!list_empty(queue))
        do_unblock(queue->next);
}

static enum rx_queue_id queue_for_port(int port)
{
    switch (port) {
    case 50001:
        return RX_PORT_50001;
    case 58688:
        return RX_PORT_58688;
    default:
        return RX_RAW;
    }
}

static unsigned int read_be16(const uint8_t *bytes)
{
    return ((unsigned int)bytes[0] << 8) | bytes[1];
}

static enum rx_queue_id packet_queue(const uint8_t *frame, int length)
{
    enum { ETH_HEADER = sizeof(struct ethhdr), IPV4_MIN = 20, TCP_MIN = 20 };
    if (length < ETH_HEADER + IPV4_MIN || read_be16(frame + 2 * ETH_ALEN) != ETH_P_IP)
        return RX_RAW;

    const uint8_t *ip = frame + ETH_HEADER;
    int ip_header = (ip[0] & 0x0f) * 4;
    int ip_length = read_be16(ip + 2);
    /* 分片需要先重组才能保证端口归属，这里交给原始接收接口。 */
    if ((ip[0] >> 4) != 4 || ip_header < IPV4_MIN || ip[9] != 6 ||
        (read_be16(ip + 6) & 0x3fff) != 0 ||
        ip_length < ip_header + TCP_MIN || ip_length > length - ETH_HEADER)
        return RX_RAW;

    const uint8_t *tcp = ip + ip_header;
    int tcp_header = (tcp[12] >> 4) * 4;
    if (tcp_header < TCP_MIN || tcp_header > ip_length - ip_header)
        return RX_RAW;
    return queue_for_port(read_be16(tcp + 2));
}

/* 调用时持有调度锁或 BKL。每次最多处理一轮硬件描述符。 */
static void receive_pending_frames(void)
{
    rx_timeout = 0;
    for (unsigned int i = 0; i < RXDESCS; ++i) {
        int length = e1000_poll(rx_buffer);
        if (length == 0)
            break;
        if (length < 0)
            continue;

        enum rx_queue_id id = packet_queue(rx_buffer, length);
        struct rx_queue *queue = &rx_queues[id];
        if (queue->count == RXDESCS)
            continue;

        unsigned int tail = (queue->head + queue->count) % RXDESCS;
        struct rx_frame *frame = &queue->frames[tail];
        frame->sequence = rx_sequence++;
        frame->length = length;
        memcpy(frame->data, rx_buffer, length);
        ++queue->count;

        wake_waiters(rx_waiters[id]);
        if (id != RX_RAW)
            wake_waiters(&recv_block_queue);
    }
}

static struct rx_queue *next_receive_queue(enum rx_queue_id id)
{
    if (id != RX_RAW)
        return rx_queues[id].count ? &rx_queues[id] : NULL;

    /* 端口 0 取全局最早的未消费帧。帧始终只保存在一个队列中。 */
    struct rx_queue *oldest = NULL;
    for (int i = 0; i < RX_QUEUE_COUNT; ++i) {
        struct rx_queue *queue = &rx_queues[i];
        if (queue->count && (!oldest ||
            queue->frames[queue->head].sequence < oldest->frames[oldest->head].sequence))
            oldest = queue;
    }
    return oldest;
}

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

int do_net_recv(void *rxbuffer, int pkt_num, int *pkt_lens, int port)
{
    enum rx_queue_id id = queue_for_port(port);
    if (!e1000 || !rxbuffer || !pkt_lens || pkt_num <= 0 ||
        pkt_num > INT32_MAX / RX_PKT_SIZE || (port != 0 && id == RX_RAW))
        return -1;

    uintptr_t buffer = (uintptr_t)rxbuffer;
    uintptr_t lengths = (uintptr_t)pkt_lens;
    int total = 0;
    for (int i = 0; i < pkt_num; ++i) {
        FINE_LOCK(&sched_lock);
        struct rx_queue *queue = next_receive_queue(id);
        while (!queue) {
            receive_pending_frames();
            queue = next_receive_queue(id);
            if (queue)
                break;
            do_block_locked(&current_running->list, rx_waiters[id]);
            FINE_LOCK(&sched_lock);
            queue = next_receive_queue(id);
        }

        struct rx_frame *frame = &queue->frames[queue->head];
        int length = frame->length;
        bool copied = copy_to_user((void *)(buffer + total), frame->data, length) &&
                      copy_to_user((void *)(lengths + i * sizeof(length)), &length, sizeof(length));
        queue->head = (queue->head + 1) % RXDESCS;
        --queue->count;
        FINE_UNLOCK(&sched_lock);
        if (!copied)
            return -1;
        total += length;
    }
    return total;
}

static bool rx_has_waiters(void)
{
    for (int i = 0; i < RX_QUEUE_COUNT; ++i) {
        if (!list_empty(rx_waiters[i]))
            return true;
    }
    return false;
}

static void e1000_handle_txqe(void)
{
    e1000_write_reg(e1000, E1000_IMC, E1000_IMC_TXQE);
    wake_waiters(&send_block_queue);
}

static void e1000_handle_rxdmt0(void)
{
    receive_pending_frames();
}

/* RXDMT0 只在跨过半环阈值时触发。少量已到的帧等一个时钟间隔再交付。 */
void net_check_rx_timeout(void)
{
    if (!rx_has_waiters() || !e1000_rx_ready()) {
        rx_timeout = 0;
        return;
    }
    uint64_t now = get_ticks();
    if (!rx_timeout) {
        rx_timeout = now + TIMER_INTERVAL;
    } else if (now >= rx_timeout) {
        receive_pending_frames();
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
