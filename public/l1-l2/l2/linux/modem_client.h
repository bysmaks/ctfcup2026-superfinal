#ifndef MODEM_CLIENT_H
#define MODEM_CLIENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <signal.h>
#include "uart_protocol.h"

struct modem_client {
    int fd;
    struct link_reader reader;
    uint8_t received[LINK_RAW_MAX], tx_raw[LINK_RAW_MAX], tx_wire[LINK_WIRE_MAX];
    uint64_t bad_frames;
};

bool modem_client_open(struct modem_client *client, const char *path);
void modem_client_close(struct modem_client *client);
bool modem_client_send(struct modem_client *client, uint8_t type, uint16_t sequence,
                        const uint8_t *data, size_t length,
                        const volatile sig_atomic_t *running);
bool modem_client_hello_valid(const uint8_t *data, uint16_t length);
/* data действителен только во время callback. false прекращает обработку. */
typedef bool (*modem_client_handler)(uint8_t type, uint16_t sequence,
                                     const uint8_t *data, uint16_t length);
bool modem_client_receive(struct modem_client *client, modem_client_handler handler);

#endif
