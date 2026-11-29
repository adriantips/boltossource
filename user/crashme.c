#include "ulibc.h"
#include "string.h"

static int recurse(int depth) {
    volatile char pad[4096];
    pad[0] = (char)depth;
    return recurse(depth + 1) + pad[0];
}

int main(int argc, char **argv) {
    const char *mode = argc > 1 ? argv[1] : "null";

    printf("crashme: pid=%d about to fault (%s)\n", getpid(), mode);

    if (!strcmp(mode, "div")) {
        __asm__ volatile("xorl %%edx, %%edx\n\t"
                         "movl $1, %%eax\n\t"
                         "xorl %%ecx, %%ecx\n\t"
                         "divl %%ecx"
                         ::: "eax", "ecx", "edx", "cc");
    } else if (!strcmp(mode, "ud")) {
        __asm__ volatile("ud2");
    } else if (!strcmp(mode, "stack")) {
        printf("crashme: recursing off the end of the stack\n");
        return recurse(0);
    } else {
        volatile int *p = (volatile int *)0;
        *p = 0x1234;
    }

    printf("crashme: still alive -- the fault did not happen\n");
    return 1;
}
