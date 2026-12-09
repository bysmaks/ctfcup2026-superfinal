#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "modem_client.h"
#include "serial_port.h"

bool modem_client_open(struct modem_client *client, const char *path)
{
    *client = (struct modem_client) { .fd = serial_open(path) };
    return client->fd >= 0;
}

void modem_client_close(struct modem_client *client)
{
    if (client->fd >= 0)
        serial_close(client->fd);
    client->fd = -1;
}

bool modem_client_send(struct modem_client *client, uint8_t type, uint16_t sequence,
                        const uint8_t *data, size_t length,
                        const volatile sig_atomic_t *running)
{
    size_t size = link_frame(client->tx_raw, client->tx_wire, type, sequence, data, length);
    return serial_write_all(client->fd, client->tx_wire, size, running);
}

bool modem_client_hello_valid(const uint8_t *data, uint16_t length)
{
    uint32_t baud = length >= 10 ? ((uint32_t)data[6] << 24) |
        ((uint32_t)data[7] << 16) | ((uint32_t)data[8] << 8) | data[9] : 0;
    if (length != LINK_HELLO_SIZE || link_u16(data) != LINK_MTU ||
        data[2] != LINK_WINDOW || data[3] != RADIO_FRAME_SIZE ||
        data[4] != RADIO_CHANNEL || data[5] != RADIO_RATE_MBPS || baud != LINK_BAUD ||
        memcmp(data + 10, RADIO_ADDRESS, sizeof(RADIO_ADDRESS)) ||
        data[15] != (LINK_CAP_DUPLEX | LINK_CAP_AUTO_ACK)) {
        fputs("ESP32 link settings mismatch; rebuild host and firmware together\n", stderr);
        return false;
    }
    return true;
}

bool modem_client_receive(struct modem_client *client, modem_client_handler handler)
{
    uint8_t data[4096];
    ssize_t length = read(client->fd, data, sizeof(data));
    if (length < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
            return true;
        perror("serial read");
        return false;
    }
    for (ssize_t i = 0; i < length; ++i) {
        int result = link_feed(&client->reader, data[i], client->received);
        if (result < 0)
            ++client->bad_frames;
        else if (result == 1 && !handler(client->received[1], link_u16(client->received + 2),
                         client->received + LINK_HEADER_SIZE, link_u16(client->received + 4)))
            return false;
    }
    return true;
}
