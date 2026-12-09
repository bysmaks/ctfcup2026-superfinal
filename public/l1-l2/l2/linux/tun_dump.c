#define _DEFAULT_SOURCE
#include <errno.h>
#include <net/if.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "tun.h"

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--help") == 0) {
        printf("Usage: %s [interface-name]\nDefault interface: %s\n",
               argv[0], DEFAULT_INTERFACE);
        return 0;
    }
    const char *name = argc > 1 ? argv[1] : DEFAULT_INTERFACE;
    if (argc > 2 || name[0] == '\0' || name[0] == '-' || strlen(name) >= IFNAMSIZ) {
        fprintf(stderr, "Usage: %s [interface-name] (1..%d characters)\n",
                argv[0], IFNAMSIZ - 1);
        return 1;
    }

    setvbuf(stdout, NULL, _IOLBF, 0);
    int fd = tun_open(name);
    if (fd < 0)
        return 1;

    printf("TUN %s opened. Configure in another terminal:\n"
           "  sudo ip addr add 10.77.1.2/30 dev %s\n"
           "  sudo ip link set dev %s mtu 1280 up\n"
           "Reading outgoing IP packets; no forwarding or replies. Ctrl+C to stop.\n",
           name, name, name);

    uint8_t packet[65576];
    unsigned long count = 0;
    int result = 0;
    for (;;) {
        ssize_t length = read(fd, packet, sizeof(packet));
        if (length < 0) {
            if (errno == EINTR)
                continue;
            perror("read TUN");
            result = 1;
            break;
        }
        if (length == 0)
            break;
        printf("\nPacket #%lu | read=%zd bytes\n", ++count, length);
        print_packet(packet, (size_t)length);
    }

    close(fd);
    return result;
}
