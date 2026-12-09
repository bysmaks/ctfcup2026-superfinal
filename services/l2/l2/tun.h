#ifndef TUN_H
#define TUN_H

#include <stddef.h>
#include <stdint.h>

#define DEFAULT_INTERFACE "nrf0"
int tun_open(const char *name);
void print_packet(const uint8_t *packet, size_t length);

#endif
