#ifndef TUN_BRIDGE_H
#define TUN_BRIDGE_H

#include <stdbool.h>

int tun_bridge_run(const char *serial_path, const char *interface_name, bool verbose, bool debug);

#endif
