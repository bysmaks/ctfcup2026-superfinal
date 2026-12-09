#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "link_protocol.h"
#include "radio_reassembly.h"
#include "radio_turn.h"
#include "modem_debug.h"

static void check_uart(size_t size, uint8_t fill)
{
    uint8_t data[LINK_MTU], raw[LINK_RAW_MAX], wire[LINK_WIRE_MAX], decoded[LINK_RAW_MAX];
    memset(data, fill, sizeof(data));
    for (size_t i = 0; i < size; i += 17)
        data[i] = 0;
    size_t count = link_frame(raw, wire, LINK_PACKET, 0x1234, data, size);
    assert(count > 0 && wire[count - 1] == 0);
    struct link_reader reader = {0};
    for (size_t i = 0; i < count; ++i)
        assert(link_feed(&reader, wire[i], decoded) == (i + 1 == count));
    assert(decoded[0] == 2 && decoded[1] == LINK_PACKET);
    assert(link_u16(decoded + 2) == 0x1234 && link_u16(decoded + 4) == size);
    assert(memcmp(decoded + LINK_HEADER_SIZE, data, size) == 0);
    assert(link_frame(raw, wire, LINK_PACKET, 0, data, LINK_MTU + 1) == 0);

    assert(link_feed(&reader, 1, decoded) == 0);
    assert(link_feed(&reader, 0, decoded) == -1);
    for (size_t i = 0; i < count; ++i)
        assert(link_feed(&reader, wire[i], decoded) == (i + 1 == count));
}

static void check_radio(uint16_t size)
{
    uint8_t packet[LINK_MTU], output[LINK_MTU], frame[RADIO_FRAME_SIZE];
    for (unsigned int i = 0; i < size; ++i)
        packet[i] = (uint8_t)(i * 37);
    packet[0] = 0x60;
    link_put16(packet + 4, size - 40);
    struct radio_reassembly rx = {0};
    unsigned int count = (size + RADIO_DATA_SIZE - 1) / RADIO_DATA_SIZE;
    uint16_t length = 0;

    for (unsigned int i = count; i-- > 0;) {
        assert(radio_fragment(frame, 0xabcd, packet, size, i));
        assert(frame[0] == 0xab && frame[1] == 0xcd && frame[4] == i);
        assert(radio_rx_push(&rx, frame, 100, output, &length) == (i == 0));
        assert(radio_rx_push(&rx, frame, 101, output, &length) == 0);
    }
    assert(length == size && memcmp(packet, output, size) == 0);
    assert(rx.completed == 1 && rx.duplicates == count);
    assert(!radio_fragment(frame, 1, packet, 0, 0));
    assert(!radio_fragment(frame, 1, packet, size, count));

    assert(radio_fragment(frame, 2, packet, size, 0));
    assert(radio_rx_push(&rx, frame, 200, output, &length) == 0);
    radio_rx_expire(&rx, 200 + RADIO_RX_TIMEOUT_MS);
    assert(rx.expired == 1);
}

int main(void)
{
    struct modem_debug diagnostic = {
        .waiting = true, .turn = 0x1234, .last_end = 0x5678, .status = 0x1e, .config = 0x0f,
        .grants = 0x12345678, .grant_failed = 9, .ends = 7, .ignored_ends = 2,
        .max_rt = 3, .tx_timeout = 4, .tx_other = 5, .last_grant_us = 600,
        .max_grant_us = 700, .rx_full = 8,
    }, decoded;
    uint8_t debug_wire[MODEM_DEBUG_SIZE];
    modem_debug_encode(debug_wire, &diagnostic);
    const uint8_t prefix[] = {1, 1, 0x12, 0x34, 0x56, 0x78, 0x1e, 0x0f, 0, 0, 0, 0,
                             0x12, 0x34, 0x56, 0x78};
    assert(!memcmp(debug_wire, prefix, sizeof(prefix)));
    assert(modem_debug_decode(&decoded, debug_wire, sizeof(debug_wire)));
    assert(decoded.waiting && decoded.turn == 0x1234 && decoded.last_end == 0x5678);
    assert(decoded.grants == 0x12345678 && decoded.grant_failed == 9 && decoded.ends == 7);
    assert(decoded.ignored_ends == 2 && decoded.max_rt == 3 && decoded.tx_timeout == 4);
    assert(decoded.tx_other == 5 && decoded.last_grant_us == 600 && decoded.max_grant_us == 700);
    assert(decoded.rx_full == 8);
    assert(!modem_debug_decode(&decoded, NULL, 0));
    assert(!modem_debug_decode(&decoded, debug_wire, sizeof(debug_wire) - 1));
    debug_wire[0] = 2;
    assert(!modem_debug_decode(&decoded, debug_wire, sizeof(debug_wire)));
    debug_wire[0] = 1;
    debug_wire[10] = 1;
    assert(!modem_debug_decode(&decoded, debug_wire, sizeof(debug_wire)));
    assert(link_crc((const uint8_t *)"123456789", 9) == 0x29b1);
    const size_t sizes[] = {0, 1, 253, 254, 255, 1280, LINK_MTU};
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        check_uart(sizes[i], 0);
        check_uart(sizes[i], 0xff);
    }
    check_radio(40);
    check_radio(54);
    check_radio(55);
    check_radio(1280);
    check_radio(LINK_MTU);
    uint8_t control[RADIO_FRAME_SIZE];
    uint16_t turn;
    uint8_t kind;
    radio_turn_frame(control, 0x1234, RADIO_TURN_GRANT);
    assert(radio_turn_parse(control, &turn, &kind));
    assert(turn == 0x1234 && kind == RADIO_TURN_GRANT);
    control[9] = 0;
    assert(!radio_turn_parse(control, &turn, &kind));
    puts("UART, fragmentation/reassembly and TURN: OK");
}
