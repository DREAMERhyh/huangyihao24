#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <unistd.h>

enum { LISTENERS = 2, FRAMES_PER_PORT = 24, FRAME_CAPACITY = 2048, ETH_HEADER = 14 };

struct listener {
    int port;
    int row;
    int received;
    uint8_t frame[FRAME_CAPACITY];
};

static struct listener listeners[LISTENERS] = {
    { .port = 50001, .row = 4 },
    { .port = 58688, .row = 6 }
};
static int start;

static int packet_port(const uint8_t *frame, int length)
{
    if (length < ETH_HEADER + 20 || frame[12] != 0x08 || frame[13] != 0x00 ||
        frame[ETH_HEADER + 9] != 6)
        return -1;
    int tcp = ETH_HEADER + (frame[ETH_HEADER] & 0xf) * 4;
    if (tcp < ETH_HEADER + 20 || tcp + 4 > length)
        return -1;
    return frame[tcp + 2] * 256 + frame[tcp + 3];
}

static void listen_port(void *arg)
{
    struct listener *listener = arg;
    int ready;
    while ((ready = __atomic_load_n(&start, __ATOMIC_ACQUIRE)) == 0)
        sys_yield();
    if (ready < 0)
        return;

    sys_move_cursor(0, listener->row);
    printf("P5 PORT %d WAIT\n", listener->port);
    for (int count = 1; count <= FRAMES_PER_PORT; ++count) {
        int length = 0;
        int result = sys_net_recv_port(listener->frame, 1, &length, listener->port);
        if (result <= 0 || length != result || length > FRAME_CAPACITY ||
            packet_port(listener->frame, length) != listener->port) {
            sys_move_cursor(0, listener->row);
            printf("P5 PORT %d FAIL frame %d\n", listener->port, count);
            return;
        }
        listener->received = count;
        if (count % 8 == 0) {
            sys_move_cursor(0, listener->row);
            printf("P5 PORT %d RX %d/%d\n", listener->port, count, FRAMES_PER_PORT);
        }
    }
}

int main(void)
{
    pthread_t threads[LISTENERS];
    int created = 0;
    for (; created < LISTENERS; ++created) {
        pthread_create(&threads[created], listen_port, &listeners[created]);
        if (threads[created] <= 0)
            break;
    }

    __atomic_store_n(&start, created == LISTENERS ? 1 : -1, __ATOMIC_RELEASE);
    for (int i = 0; i < created; ++i)
        pthread_join(threads[i]);

    sys_move_cursor(0, 8);
    if (created != LISTENERS || listeners[0].received != FRAMES_PER_PORT ||
        listeners[1].received != FRAMES_PER_PORT) {
        printf("P5 PORTS FAIL threads=%d 50001=%d 58688=%d\n",
               created, listeners[0].received, listeners[1].received);
        return 1;
    }
    printf("P5 PORTS PASS 50001=%d 58688=%d\n", listeners[0].received, listeners[1].received);
    return 0;
}
