#ifndef UART_PROTOCOL_H
#define UART_PROTOCOL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "link_config.h"
#include "wire_bytes.h"

enum { LINK_PING = 1, LINK_HELLO, LINK_PACKET, LINK_RESULT, LINK_RX_PACKET, LINK_STATS };
enum { LINK_TX_OK = 0, LINK_TX_ERROR = 1, LINK_BAD_PACKET = 2 };

#define LINK_HEADER_SIZE 6
#define LINK_RAW_MAX (LINK_HEADER_SIZE + LINK_MTU + 2)
#define LINK_WIRE_MAX (LINK_RAW_MAX + LINK_RAW_MAX / 254 + 2)
#define LINK_HELLO_SIZE 16
#define LINK_CAP_DUPLEX 1
#define LINK_CAP_AUTO_ACK 2

static inline uint16_t link_crc(const uint8_t *data, size_t length)
{
    static const uint16_t table[16] = {
        0x0000, 0x1021, 0x2042, 0x3063, 0x4084, 0x50a5, 0x60c6, 0x70e7,
        0x8108, 0x9129, 0xa14a, 0xb16b, 0xc18c, 0xd1ad, 0xe1ce, 0xf1ef,
    };
    uint16_t crc = 0xffff;
    for (size_t i = 0; i < length; ++i) {
        crc = (uint16_t)((crc << 4) ^ table[(crc >> 12) ^ (data[i] >> 4)]);
        crc = (uint16_t)((crc << 4) ^ table[(crc >> 12) ^ (data[i] & 15)]);
    }
    return crc;
}

/* COBS убирает нулевые байты из кадра; 0 разделяет кадры в UART-потоке. */
static inline size_t link_encode(const uint8_t *raw, size_t length, uint8_t *wire)
{
    size_t code_at = 0, out = 1;
    uint8_t code = 1;
    for (size_t i = 0; i < length; ++i) {
        if (raw[i] == 0) {
            wire[code_at] = code;
            code_at = out++;
            code = 1;
        } else {
            wire[out++] = raw[i];
            if (++code == 0xff) {
                wire[code_at] = code;
                code_at = out++;
                code = 1;
            }
        }
    }
    wire[code_at] = code;
    wire[out++] = 0;
    return out;
}

static inline size_t link_frame(uint8_t *raw, uint8_t *wire, uint8_t type,
                               uint16_t sequence, const uint8_t *data, size_t length)
{
    if (length > LINK_MTU)
        return 0;
    raw[0] = LINK_VERSION;
    raw[1] = type;
    link_put16(raw + 2, sequence);
    link_put16(raw + 4, (uint16_t)length);
    if (length)
        memcpy(raw + LINK_HEADER_SIZE, data, length);
    size_t size = LINK_HEADER_SIZE + length;
    link_put16(raw + size, link_crc(raw, size));
    return link_encode(raw, size + 2, wire);
}

struct link_reader {
    uint8_t wire[LINK_WIRE_MAX];
    size_t used;
    bool discard;
};

/* 1: кадр готов в raw; 0: ждём ещё байты; -1: повреждённый/слишком большой кадр. */
static inline int link_feed(struct link_reader *reader, uint8_t byte, uint8_t *raw)
{
    if (byte) {
        if (reader->used == sizeof(reader->wire))
            reader->discard = true;
        if (!reader->discard)
            reader->wire[reader->used++] = byte;
        return 0;
    }
    size_t size = reader->used;
    reader->used = 0;
    if (reader->discard) {
        reader->discard = false;
        return -1;
    }
    if (size == 0)
        return 0;

    size_t in = 0, out = 0;
    while (in < size) {
        uint8_t code = reader->wire[in++];
        size_t count = (size_t)code - 1;
        if (count > size - in || count > LINK_RAW_MAX - out)
            return -1;
        memcpy(raw + out, reader->wire + in, count);
        in += count;
        out += count;
        if (code != 0xff && in < size) {
            if (out == LINK_RAW_MAX)
                return -1;
            raw[out++] = 0;
        }
    }
    if (out < LINK_HEADER_SIZE + 2 || raw[0] != LINK_VERSION ||
        link_u16(raw + 4) > LINK_MTU ||
        out != (size_t)LINK_HEADER_SIZE + link_u16(raw + 4) + 2 ||
        link_crc(raw, out - 2) != link_u16(raw + out - 2))
        return -1;
    return 1;
}

#endif
