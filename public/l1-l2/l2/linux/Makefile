CC ?= cc
CFLAGS ?= -O2 -std=c11 -Wall -Wextra -Wpedantic
COMMON = ../../common
SOURCES = tun_radio.c tun_bridge.c modem_client.c serial_port.c tun.c
HEADERS = tun.h tun_bridge.h modem_client.h serial_port.h host_time.h $(wildcard $(COMMON)/*.h)

.PHONY: all clean
all: tun_dump tun_radio

tun_dump: tun_dump.c tun.c tun.h
	$(CC) $(CPPFLAGS) $(CFLAGS) tun_dump.c tun.c $(LDFLAGS) $(LDLIBS) -o $@

tun_radio: $(SOURCES) $(HEADERS)
	$(CC) $(CPPFLAGS) -I$(COMMON) $(CFLAGS) $(SOURCES) $(LDFLAGS) $(LDLIBS) -o $@

clean:
	rm -f tun_dump tun_radio
