#ifndef SERIAL_PORT_H
#define SERIAL_PORT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <signal.h>

int serial_open(const char *path);
void serial_close(int fd);
/* Полная запись с прежними таймаутом и обработкой отмены по сигналу. */
bool serial_write_all(int fd, const uint8_t *data, size_t size,
                       const volatile sig_atomic_t *running);

#endif
