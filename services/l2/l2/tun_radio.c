#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "tun.h"
#include "tun_bridge.h"

int main(int argc, char **argv)
{
    if (argc < 2 || strcmp(argv[1], "--help") == 0) {
        printf("Usage: %s SERIAL [INTERFACE] [--verbose] [--debug]\nExample: %s /dev/ttyUSB0 nrf0\n",
               argv[0], argv[0]);
        return argc == 2 ? 0 : 1;
    }
    const char *name = DEFAULT_INTERFACE;
    bool named = false, verbose = false, debug = false;
    for (int i = 2; i < argc; ++i) {
        if (strcmp(argv[i], "--verbose") == 0)
            verbose = true;
        else if (strcmp(argv[i], "--debug") == 0)
            debug = true;
        else if (!named && argv[i][0] != '-') {
            name = argv[i];
            named = true;
        } else {
            fputs("Unknown argument; use --help\n", stderr);
            return 1;
        }
    }
    return tun_bridge_run(argv[1], name, verbose, debug);
}
