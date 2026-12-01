#include <stdint.h>
#include <stdio.h>
#include <unistd.h>

enum { SHARED_KEY = 0x6731, OTHER_KEY = 0x6732, LAST_WORD = 511, TOUCH_PAGES = 12 };

int main(void)
{
    sys_move_cursor(1, 1);
    volatile uint64_t *first = sys_shmpageget(SHARED_KEY);
    volatile uint64_t *alias = sys_shmpageget(SHARED_KEY);
    volatile uint64_t *other = sys_shmpageget(OTHER_KEY);
    if (!first || !alias || !other || first == alias || first == other || alias == other) {
        printf("P4 SHMCHECK FAIL initial addresses\n");
        return 1;
    }

    first[0] = 0x13579001UL;
    alias[LAST_WORD] = 0x13579002UL;
    other[0] = 0x24680001UL;
    if (alias[0] != 0x13579001UL || first[LAST_WORD] != 0x13579002UL) {
        printf("P4 SHMCHECK FAIL alias contents\n");
        return 1;
    }

    sys_shmpagedt((void *)first);
    first[0] = 0x35790001UL;       /* 原 VA 现在重新按需映射一张私有页。 */
    for (int i = 0; i < TOUCH_PAGES; ++i) {
        volatile uint64_t *page = (volatile uint64_t *)(0x1d000000UL + (uintptr_t)i * 4096);
        page[0] = (uint64_t)i + 1;
    }

    volatile uint64_t *again = sys_shmpageget(SHARED_KEY);
    if (!again || again == first || again == alias || again == other ||
        again[0] != 0x13579001UL || again[LAST_WORD] != 0x13579002UL ||
        first[0] != 0x35790001UL || first[LAST_WORD] != 0 || other[0] != 0x24680001UL) {
        printf("P4 SHMCHECK FAIL detach or swap isolation\n");
        return 1;
    }

    sys_shmpagedt((void *)alias);
    sys_shmpagedt((void *)again);
    volatile uint64_t *fresh = sys_shmpageget(SHARED_KEY);
    if (!fresh || fresh[0] != 0 || fresh[LAST_WORD] != 0 || other[0] != 0x24680001UL) {
        printf("P4 SHMCHECK FAIL key reuse\n");
        return 1;
    }
    sys_shmpagedt((void *)fresh);
    sys_shmpagedt((void *)other);
    printf("P4 SHMCHECK PASS\n");
    return 0;
}
