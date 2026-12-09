#define _DEFAULT_SOURCE

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/if_tun.h>
#include <net/if.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "tun.h"
#define PREVIEW_BYTES 32

static unsigned int be16(const uint8_t *p)
{
    return ((unsigned int)p[0] << 8) | p[1];
}

static void preview(const uint8_t *data, size_t length)
{
    size_t shown = length < PREVIEW_BYTES ? length : PREVIEW_BYTES;
    printf("  data (%zu bytes):", length);
    for (size_t i = 0; i < shown; ++i)
        printf(" %02X", data[i]);
    printf("  | ");
    for (size_t i = 0; i < shown; ++i)
        putchar(data[i] >= 32 && data[i] <= 126 ? data[i] : '.');
    puts(length > shown ? " ..." : "");
}

static void print_transport(unsigned int protocol, const uint8_t *data, size_t length)
{
    if (protocol == 17) { /* UDP */
        if (length < 8) {
            puts("  UDP: truncated header");
            return;
        }
        unsigned int udp_length = be16(data + 4);
        if (udp_length < 8 || udp_length > length) {
            printf("  UDP: invalid length %u (available %zu)\n", udp_length, length);
            return;
        }
        printf("  UDP %u -> %u | length=%u payload=%u\n",
               be16(data), be16(data + 2), udp_length, udp_length - 8);
        preview(data + 8, udp_length - 8);
    } else if (protocol == 6) { /* TCP */
        if (length < 20) {
            puts("  TCP: truncated header");
            return;
        }
        unsigned int header = (data[12] >> 4) * 4;
        if (header < 20 || header > length) {
            puts("  TCP: invalid header length");
            return;
        }
        printf("  TCP %u -> %u | flags=0x%02X payload=%zu\n",
               be16(data), be16(data + 2), data[13], length - header);
        preview(data + header, length - header);
    } else if (protocol == 1 || protocol == 58) { /* ICMP / ICMPv6 */
        if (length < 4) {
            puts("  ICMP: truncated header");
            return;
        }
        printf("  %s type=%u code=%u\n",
               protocol == 1 ? "ICMP" : "ICMPv6", data[0], data[1]);
        preview(data + 4, length - 4);
    } else {
        printf("  protocol/next-header=%u (not decoded)\n", protocol);
        preview(data, length);
    }
}

void print_packet(const uint8_t *packet, size_t length)
{
    if (length == 0)
        return;

    unsigned int version = packet[0] >> 4;
    char source[INET6_ADDRSTRLEN], destination[INET6_ADDRSTRLEN];

    if (version == 4) {
        if (length < 20) {
            puts("IPv4: truncated header");
            return;
        }
        unsigned int header = (packet[0] & 0x0f) * 4;
        unsigned int total = be16(packet + 2);
        if (header < 20 || header > length || total < header || total > length) {
            puts("IPv4: invalid header or total length");
            return;
        }
        inet_ntop(AF_INET, packet + 12, source, sizeof(source));
        inet_ntop(AF_INET, packet + 16, destination, sizeof(destination));
        printf("IPv4 %s -> %s | bytes=%u ttl=%u protocol=%u\n",
               source, destination, total, packet[8], packet[9]);

        unsigned int fragment = be16(packet + 6);
        if (fragment & 0x3fff) { /* MF или ненулевой fragment offset. */
            printf("  IPv4 fragment: id=%u offset=%u more=%u (not reassembled)\n",
                   be16(packet + 4), (fragment & 0x1fff) * 8,
                   !!(fragment & 0x2000));
            preview(packet + header, total - header);
            return;
        }
        print_transport(packet[9], packet + header, total - header);
    } else if (version == 6) {
        if (length < 40) {
            puts("IPv6: truncated header");
            return;
        }
        unsigned int total = 40 + be16(packet + 4);
        if (total > length) {
            puts("IPv6: truncated payload");
            return;
        }
        inet_ntop(AF_INET6, packet + 8, source, sizeof(source));
        inet_ntop(AF_INET6, packet + 24, destination, sizeof(destination));
        printf("IPv6 %s -> %s | bytes=%u hop-limit=%u next-header=%u\n",
               source, destination, total, packet[7], packet[6]);
        print_transport(packet[6], packet + 40, total - 40);
    } else {
        printf("Unknown IP version %u | bytes=%zu\n", version, length);
        preview(packet, length);
    }
}

int tun_open(const char *name)
{
    if (!name || !name[0] || strlen(name) >= IFNAMSIZ || strchr(name, '%')) {
        errno = EINVAL;
        perror("TUN interface name");
        return -1;
    }
    int fd = open("/dev/net/tun", O_RDWR);
    if (fd < 0) {
        perror("open /dev/net/tun");
        return -1;
    }

    struct ifreq request = { 0 };
    request.ifr_flags = (short)(IFF_TUN | IFF_NO_PI | IFF_TUN_EXCL);
    memcpy(request.ifr_name, name, strlen(name) + 1);
    if (ioctl(fd, TUNSETIFF, &request) < 0) {
        perror("TUNSETIFF (need root/CAP_NET_ADMIN and an unused interface name)");
        close(fd);
        return -1;
    }
    return fd;
}

