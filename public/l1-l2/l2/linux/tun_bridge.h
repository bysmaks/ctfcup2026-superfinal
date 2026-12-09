#ifndef TUN_BRIDGE_H
#define TUN_BRIDGE_H

#include <stdbool.h>

/* Существующий двусторонний мост, один запуск на процесс. */
int tun_bridge_run(const char *serial_path, const char *interface_name, bool verbose);

#endif
