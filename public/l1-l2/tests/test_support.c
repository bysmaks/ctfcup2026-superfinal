#include <assert.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "modem_client.h"

static unsigned int received;
static uint8_t expected[1280];

static bool on_message(uint8_t type, uint16_t sequence, const uint8_t *data, uint16_t length)
{
    assert(type == LINK_RX_PACKET && sequence == 123);
    assert(length == sizeof(expected) && memcmp(data, expected, length) == 0);
    ++received;
    return true;
}

int main(void)
{
    assert(link_crc((const uint8_t *)"123456789", 9) == 0x29b1);
    int fds[2];
    assert(pipe(fds) == 0);
    struct modem_client receiver = { .fd = fds[0] };
    struct modem_client sender = { .fd = fds[1] };
    for (unsigned int i = 0; i < sizeof(expected); ++i)
        expected[i] = (uint8_t)i;

    uint8_t raw[LINK_RAW_MAX], wire[LINK_WIRE_MAX];
    size_t size = link_frame(raw, wire, LINK_RX_PACKET, 123, expected, sizeof(expected));
    assert(write(fds[1], wire, 3) == 3);
    assert(modem_client_receive(&receiver, on_message) && received == 0);
    assert(write(fds[1], wire + 3, size - 3) == (ssize_t)size - 3);
    assert(modem_client_receive(&receiver, on_message) && received == 1);
    const uint8_t bad[] = {1, 0};
    assert(write(fds[1], bad, sizeof(bad)) == sizeof(bad));
    volatile sig_atomic_t running = 1;
    assert(modem_client_send(&sender, LINK_RX_PACKET, 123, expected, sizeof(expected), &running));
    assert(modem_client_receive(&receiver, on_message) && received == 2);
    assert(receiver.bad_frames == 1);
    running = 0;
    assert(!modem_client_send(&sender, LINK_PING, 0, NULL, 0, &running));

    uint8_t hello[LINK_HELLO_SIZE] = {0};
    link_put16(hello, LINK_MTU);
    hello[2] = LINK_WINDOW;
    hello[3] = RADIO_FRAME_SIZE;
    link_put32(hello + 6, LINK_BAUD);
    hello[15] = LINK_CAP_DUPLEX | LINK_CAP_AUTO_ACK;
    assert(modem_client_hello_valid(hello, sizeof(hello)));
    /* Радиополя — непрозрачная телеметрия, не готовые ответы на L1. */
    memset(hello + 10, 0xaa, 5);
    hello[4] = hello[5] = 0xaa;
    assert(modem_client_hello_valid(hello, sizeof(hello)));
    ++hello[2];
    assert(!modem_client_hello_valid(hello, sizeof(hello)));
    assert(!modem_client_hello_valid(NULL, 0));
    close(fds[0]);
    close(fds[1]);
    puts("UART support: OK");
}
