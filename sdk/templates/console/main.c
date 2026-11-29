#include "ulibc.h"
#include "stdio.h"
#include "stdlib.h"
#include "string.h"

int main(int argc, char **argv) {
    if (bolt_abi() != BOLT_ABI_VERSION) {
        printf("@NAME@: built for BoltOS ABI %d, this kernel speaks %d\n",
               BOLT_ABI_VERSION, bolt_abi());
        return 1;
    }

    printf("@NAME@: running as pid %d\n", getpid());

    for (int i = 1; i < argc; i++)
        printf("  argv[%d] = %s\n", i, argv[i]);

    int fd = open("/tmp/@NAME@.txt", O_WRONLY | O_CREAT | O_TRUNC);
    if (fd >= 0) {
        const char *msg = "@NAME@ was here\n";
        write(fd, msg, strlen(msg));
        close(fd);
    }

    return 0;
}
