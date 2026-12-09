#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "tun.h"
#include "tun_bridge.h"

int main(int argc, char **argv)
{
    if (argc < 2 || argc > 4 || strcmp(argv[1], "--help") == 0) {
        printf("Usage: %s SERIAL [INTERFACE] [--verbose]\nExample: %s /dev/ttyUSB0 nrf0\n",
               argv[0], argv[0]);
        return argc == 2 ? 0 : 1;
    }
    const char *name = argc > 2 ? argv[2] : DEFAULT_INTERFACE;
    bool verbose = argc == 4 && strcmp(argv[3], "--verbose") == 0;
    if (argc == 4 && !verbose) {
        fputs("Unknown option; use --verbose\n", stderr);
        return 1;
    }
    return tun_bridge_run(argv[1], name, verbose);
}
