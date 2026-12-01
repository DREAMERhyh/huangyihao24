#include <stdint.h>
#include <stdio.h>
#include <unistd.h>

enum { PAGE_BYTES = 4096, LOAD_PAGES = 6, WORDS_PER_PAGE = PAGE_BYTES / 8 };

/* 来自镜像的非零数据跨多页，换页后仍应与镜像内容一致。 */
static const volatile unsigned char loaded[LOAD_PAGES][PAGE_BYTES] = {
    { [0] = 11, [PAGE_BYTES - 1] = 51 },
    { [0] = 12, [PAGE_BYTES - 1] = 52 },
    { [0] = 13, [PAGE_BYTES - 1] = 53 },
    { [0] = 14, [PAGE_BYTES - 1] = 54 },
    { [0] = 15, [PAGE_BYTES - 1] = 55 },
    { [0] = 16, [PAGE_BYTES - 1] = 56 },
};

/* 相邻的 VA 分别跨过 Sv39 的 2 MiB 和 1 GiB 边界。 */
static const uintptr_t page_va[] = {
    0x17fff000UL, 0x18000000UL, 0x18001000UL, 0x181ff000UL,
    0x18200000UL, 0x18201000UL, 0x3ffff000UL, 0x40000000UL,
    0x40001000UL, 0x401ff000UL, 0x40200000UL, 0x40201000UL,
};

#define DATA_PAGES ((int)(sizeof(page_va) / sizeof(page_va[0])))

static uint64_t pattern(int round, int page, int word)
{
    return ((uint64_t)round << 56) | ((uint64_t)page << 40) |
           (0x13579b00UL + (uint64_t)word);
}

static int check_loaded(void)
{
    for (int page = 0; page < LOAD_PAGES; ++page) {
        if (loaded[page][0] != 11 + page || loaded[page][PAGE_BYTES / 2] != 0 ||
            loaded[page][PAGE_BYTES - 1] != 51 + page) {
            printf("P4 VMCHECK FAIL loaded page %d\n", page);
            return 0;
        }
    }
    return 1;
}

int main(void)
{
    sys_move_cursor(1, 1);
    if (!check_loaded())
        return 1;

    volatile unsigned char *edge = (volatile unsigned char *)0x1a1ffffcUL;
    for (int i = 0; i < 8; ++i)
        edge[i] = 0x80 + i;

    for (int round = 1; round <= 2; ++round) {
        for (int i = 0; i < DATA_PAGES; ++i) {
            volatile uint64_t *page = (volatile uint64_t *)page_va[i];
            for (int word = 0; word < WORDS_PER_PAGE; ++word)
                page[word] = pattern(round, i, word);
        }
        for (int i = DATA_PAGES - 1; i >= 0; --i) {
            volatile uint64_t *page = (volatile uint64_t *)page_va[i];
            for (int word = 0; word < WORDS_PER_PAGE; ++word) {
                if (page[word] != pattern(round, i, word)) {
                    printf("P4 VMCHECK FAIL round %d page %d word %d\n", round, i, word);
                    return 1;
                }
            }
        }
    }

    for (int i = 0; i < 8; ++i) {
        if (edge[i] != 0x80 + i) {
            printf("P4 VMCHECK FAIL boundary byte %d\n", i);
            return 1;
        }
    }
    if (!check_loaded())
        return 1;
    printf("P4 VMCHECK PASS\n");
    return 0;
}
