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
    assert(type == LINK_RX_PACKET && sequence == 40000);
    assert(length == sizeof(expected) && memcmp(data, expected, length) == 0);
    ++received;
    return true;
}

int main(void)
{
    int fds[2];
    assert(pipe(fds) == 0);
    struct modem_client client = { .fd = fds[0] };
    uint8_t raw[LINK_RAW_MAX], wire[LINK_WIRE_MAX];
    for (unsigned int i = 0; i < sizeof(expected); ++i)
        expected[i] = (uint8_t)i;
    size_t size = link_frame(raw, wire, LINK_RX_PACKET, 40000, expected, sizeof(expected));
    assert(write(fds[1], wire, 3) == 3);
    assert(modem_client_receive(&client, on_message) && received == 0);
    assert(write(fds[1], wire + 3, size - 3) == (ssize_t)size - 3);
    assert(modem_client_receive(&client, on_message) && received == 1);
    const uint8_t bad[] = {1, 0};
    assert(write(fds[1], bad, sizeof(bad)) == sizeof(bad));
    assert(write(fds[1], wire, size) == (ssize_t)size);
    assert(modem_client_receive(&client, on_message) && received == 2);
    assert(client.bad_frames == 1);

    volatile sig_atomic_t running = 1;
    struct modem_client sender = { .fd = fds[1] };
    assert(modem_client_send(&sender, LINK_RX_PACKET, 40000, expected, sizeof(expected), &running));
    assert(modem_client_receive(&client, on_message) && received == 3);
    running = 0;
    assert(!modem_client_send(&sender, LINK_PING, 0, NULL, 0, &running));

    uint8_t hello[LINK_HELLO_SIZE] = {0};
    link_put16(hello, LINK_MTU);
    hello[2] = LINK_WINDOW;
    hello[3] = RADIO_FRAME_SIZE;
    hello[4] = RADIO_CHANNEL;
    hello[5] = RADIO_RATE_MBPS;
    link_put32(hello + 6, LINK_BAUD);
    memcpy(hello + 10, RADIO_ADDRESS, sizeof(RADIO_ADDRESS));
    hello[15] = LINK_CAP_DUPLEX | LINK_CAP_AUTO_ACK;
    assert(modem_client_hello_valid(hello, sizeof(hello)));
    ++hello[4];
    assert(!modem_client_hello_valid(hello, sizeof(hello)));
    assert(!modem_client_hello_valid(NULL, 0));
    close(fds[0]);
    close(fds[1]);
    puts("Modem UART stream, cancellation and handshake: OK");
}
