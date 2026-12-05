#include <stdio.h>
#include <unistd.h>
#include <stdint.h>

/* 一次发送 128 帧，覆盖 64 项发送环的回绕和复用。 */
enum { FRAME_COUNT = 128 };

static uint8_t frame[60] = {
    /* Ethernet 广播，源 MAC 为课程开发板的地址。 */
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0x00, 0x0a, 0x35, 0x00, 0x1e, 0x53, 0x08, 0x00,
    /* IPv4 长度 46、校验和 0xb8be，使用测试源地址和本地广播。 */
    0x45, 0x00, 0x00, 46, 0x00, 0x00, 0x00, 0x00,
    64, 17, 0xb8, 0xbe, 192, 0, 2, 1, 255, 255, 255, 255,
    /* UDP 端口 50000，长度 26。末字节放序号。 */
    0xc3, 0x50, 0xc3, 0x50, 0x00, 26, 0x00, 0x00,
    'O', 'S', 'L', 'A', 'B', ' ', 'P', '5', ' ', 'T', 'X',
};

int main(void)
{
    sys_move_cursor(0, 0);
    printf("> [SEND] sending %d frames\n", FRAME_COUNT);

    for (int i = 1; i <= FRAME_COUNT; ++i) {
        frame[sizeof(frame) - 1] = (uint8_t)i;
        if (sys_net_send(frame, sizeof(frame)) != (int)sizeof(frame)) {
            printf("> [SEND] failed at frame %d/%d\n", i, FRAME_COUNT);
            return 1;
        }
    }

    printf("> [SEND] P5 TX PASS %d/%d\n", FRAME_COUNT, FRAME_COUNT);
    return 0;
}
