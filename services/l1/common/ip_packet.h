#ifndef IP_PACKET_H
#define IP_PACKET_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "wire_bytes.h"

static inline bool radio_ip_valid(const uint8_t *packet, size_t length)
{
    if (length >= 20 && packet[0] >> 4 == 4) {
        size_t header = (packet[0] & 15) * 4;
        return header >= 20 && header <= length && link_u16(packet + 2) == length;
    }
    if (length >= 40 && packet[0] >> 4 == 6)
        return (size_t)40 + link_u16(packet + 4) == length;
    return false;
}

static inline uint16_t ip_udp_payload_length(const uint8_t *packet, size_t length)
{
    size_t header;
    if (length >= 20 && packet[0] >> 4 == 4) {
        header = (packet[0] & 15) * 4;
        if (packet[9] != 17 || (link_u16(packet + 6) & 0x3fff) || header < 20)
            return 0;
    } else if (length >= 40 && packet[0] >> 4 == 6 && packet[6] == 17) {
        header = 40;
    } else {
        return 0;
    }
    if (header + 8 > length)
        return 0;
    unsigned int size = link_u16(packet + header + 4);
    return size >= 8 && size <= length - header ? (uint16_t)(size - 8) : 0;
}

#endif
