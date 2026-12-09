CC ?= cc
CFLAGS ?= -O2 -std=c11 -Wall -Wextra -Wpedantic

.PHONY: all clean test
all: tun_dump tun_radio

tun_dump: tun_dump.c tun.c tun.h
	$(CC) $(CPPFLAGS) $(CFLAGS) tun_dump.c tun.c $(LDFLAGS) $(LDLIBS) -o $@

RADIO_SOURCES = tun_radio.c tun_bridge.c modem_client.c serial_port.c tun.c
RADIO_HEADERS = tun.h tun_bridge.h modem_client.h serial_port.h host_time.h $(wildcard ../common/*.h)

tun_radio: $(RADIO_SOURCES) $(RADIO_HEADERS)
	$(CC) $(CPPFLAGS) -I../common $(CFLAGS) $(RADIO_SOURCES) $(LDFLAGS) $(LDLIBS) -o $@

test:
	PYTHONDONTWRITEBYTECODE=1 python3 -m unittest discover -s ../tests -v

clean:
	rm -f tun_dump tun_radio
